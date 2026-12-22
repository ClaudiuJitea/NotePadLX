// FixParser for Notepad++ by Chris Taylor (https://github.com/chtaylo3/fix-parser) - GPL-2.0 (see LICENSE)
//
// NPLX: FixParser, ported to NotePadLX (Linux) on the plugin kit. The parser library (upstream/: delimiter
// normalizer, framer, tokenizer, QuickFIX dictionary reader, pretty-printer, field renderer) is upstream's,
// unchanged; pugixml 1.16 (MIT) is the copy NotePadLX vendors. The QuickFIX dictionaries (dictionaries/, QuickFIX
// Software License 1.0, see dictionaries/NOTICE) are installed beside the plugin. This file is upstream's
// src/plugin/PluginDefinition.cpp and src/ui/FixPanel.cpp on Qt: Pretty-print FIX log (one undo step), the hover
// calltip, and the docked panel (history of inspected messages, field tree) opened by double-clicking a FIX line.

#include <QDir>
#include <QFileInfo>
#include <QListWidget>
#include <QPointer>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "DelimiterNormalizer.h"
#include "DictionaryCache.h"
#include "FieldRenderer.h"
#include "FixParser.h"
#include "MessageFramer.h"
#include "ParseResult.h"
#include "PrettyPrinter.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using namespace fixparser;

namespace
{
	constexpr int nbFunc = 4;
	FuncItem funcItem[nbFunc];
	constexpr int kDwellMs = 300;
	constexpr std::size_t kMaxHistory = 50;

	std::unique_ptr<DictionaryCache> g_dictCache;

	struct DocState
	{
		int mode = 1; // 1 = hover, 2 = dock
		int activeRow = -1; // line that last updated the dock via double-click
	};
	std::map<intptr_t, DocState> g_docState;

	std::string moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath().toStdString();
		return std::string();
	}

	DictionaryCache* dictCache()
	{
		if (!g_dictCache)
			g_dictCache = std::make_unique<DictionaryCache>(moduleDir() + "/dictionaries");
		return g_dictCache.get();
	}

	intptr_t currentBufferId() { return static_cast<intptr_t>(nplx::host().npp(NPPM_GETCURRENTBUFFERID)); }

	std::string lineText(Sci_Position line)
	{
		const nplx::Host& h = nplx::host();
		std::string s = h.textRange(h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)));
		return s;
	}

	std::string fieldValue(const ParseResult& r, int tag)
	{
		for (const auto* vec : { &r.header, &r.body, &r.trailer })
			for (const auto& f : *vec)
				if (f.tag == tag)
					return f.value;
		return std::string();
	}

	bool isAdminMsgType(const std::string& m)
	{
		return m == "0" || m == "1" || m == "2" || m == "3" || m == "4" || m == "5" || m == "A";
	}

	ParseResult parseLine(const std::string& line)
	{
		ParseResult r = FixParser::parse(line, nullptr);
		if (!r.isFix)
			return r;
		const Dictionary* d = dictCache()->forMessage(r.beginString, fieldValue(r, 1128), isAdminMsgType(r.msgType));
		if (d)
			r = FixParser::parse(line, d);
		return r;
	}

	// ---- the panel (upstream FixPanel)
	class FixPanel : public QWidget
	{
	public:
		FixPanel()
		{
			setObjectName(QStringLiteral("FixParserPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			auto* split = new QSplitter(Qt::Vertical, this);
			_historyList = new QListWidget(split);
			_historyList->setObjectName(QStringLiteral("history"));
			_tree = new QTreeWidget(split);
			_tree->setObjectName(QStringLiteral("fields"));
			_tree->setHeaderHidden(true);
			split->setStretchFactor(0, 1);
			split->setStretchFactor(1, 3);
			layout->addWidget(split);
			connect(_historyList, &QListWidget::currentRowChanged, this, [this](int row) {
				if (row >= 0 && static_cast<std::size_t>(row) < _history.size())
					renderTree(_history[static_cast<std::size_t>(row)].result);
			});
		}

		void showParse(const ParseResult& result, const QString& label)
		{
			_history.insert(_history.begin(), Entry{ label, result });
			if (_history.size() > kMaxHistory)
				_history.pop_back();
			const QSignalBlocker b(_historyList);
			_historyList->insertItem(0, label);
			while (_historyList->count() > static_cast<int>(kMaxHistory))
				delete _historyList->takeItem(kMaxHistory);
			_historyList->setCurrentRow(0);
			renderTree(result);
		}

	private:
		struct Entry
		{
			QString label;
			ParseResult result;
		};

		static void addFields(QTreeWidgetItem* parent, const std::vector<ParsedField>& fields)
		{
			for (const auto& f : fields)
				new QTreeWidgetItem(parent, { QString::fromStdString(FieldRenderer::formatField(f)) });
		}

		void renderTree(const ParseResult& result)
		{
			_tree->clear();
			QString head = QStringLiteral("Header");
			if (!result.msgType.empty())
			{
				head += QStringLiteral("  (") + QString::fromStdString(result.msgType);
				if (!result.msgTypeName.empty())
					head += QLatin1Char(' ') + QString::fromStdString(result.msgTypeName);
				head += QLatin1Char(')');
			}
			auto* header = new QTreeWidgetItem(_tree, { head });
			addFields(header, result.header);
			auto* body = new QTreeWidgetItem(_tree, { QStringLiteral("Body") });
			addFields(body, result.body);
			if (!result.trailer.empty())
				addFields(new QTreeWidgetItem(_tree, { QStringLiteral("Trailer") }), result.trailer);
			if (!result.diagnostics.empty())
			{
				auto* diag = new QTreeWidgetItem(_tree, { QStringLiteral("Diagnostics") });
				for (const auto& d : result.diagnostics)
					new QTreeWidgetItem(diag, { QString::fromStdString(d.message) });
			}
			header->setExpanded(true);
			body->setExpanded(true);
		}

		QListWidget* _historyList;
		QTreeWidget* _tree;
		std::vector<Entry> _history;
	};

	QPointer<FixPanel> g_panel;

	void ensurePanelRegistered()
	{
		if (g_panel)
			return;
		g_panel = new FixPanel;
		static DockedWidgetData data;
		data.hClient = g_panel;
		data.pszName = "FIX Parser";
		data.dlgID = 1; // index of the "Show panel" command
		data.uMask = DWS_DF_CONT_RIGHT;
		data.pszModuleName = "FixParser.so";
		nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
	}

	void showPanel(bool show)
	{
		ensurePanelRegistered();
		nplx::host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	}

	bool panelVisible() { return g_panel && g_panel->isVisible(); }

	QString makeHistoryLabel(Sci_Position line, const ParseResult& r)
	{
		QString label = QStringLiteral("Line %1: 35=").arg(line + 1) + QString::fromStdString(r.msgType);
		if (!r.msgTypeName.empty())
			label += QLatin1Char(' ') + QString::fromStdString(r.msgTypeName);
		return label;
	}

	void onDwellStart(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position pos = n->position;
		if (pos < 0)
			return;
		const Sci_Position line = h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
		const ParseResult r = parseLine(lineText(line));
		if (!r.isFix)
		{
			h.sci(SCI_CALLTIPCANCEL);
			return;
		}
		const std::string tip = FieldRenderer::toCalltip(r);
		h.sci(SCI_CALLTIPSHOW, static_cast<WPARAM>(pos), reinterpret_cast<LPARAM>(tip.c_str()));
	}

	void onDoubleClick(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		Sci_Position line = n->line;
		if (line < 0)
			line = h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(n->position));
		const ParseResult r = parseLine(lineText(line));
		if (!r.isFix)
			return; // double-click on non-FIX line does nothing
		DocState& st = g_docState[currentBufferId()];
		if (st.mode == 2 && st.activeRow == static_cast<int>(line) && panelVisible())
		{
			showPanel(false); // exit Mode 2
			st.mode = 1;
			st.activeRow = -1;
			return;
		}
		ensurePanelRegistered();
		g_panel->showParse(r, makeHistoryLabel(line, r));
		showPanel(true);
		st.mode = 2;
		st.activeRow = static_cast<int>(line);
	}

	void cmdPrettyPrint()
	{
		const nplx::Host& h = nplx::host();
		const LRESULT cp = h.sci(SCI_GETCODEPAGE);
		if (cp != SC_CP_UTF8 && cp != 0)
		{
			nplx::messageBox("FIX Parser", "Unsupported buffer encoding. Save as UTF-8 and retry.", true);
			return;
		}
		const char* doc = reinterpret_cast<const char*>(h.sci(SCI_GETCHARACTERPOINTER));
		const Sci_Position len = h.sci(SCI_GETLENGTH);
		if (!doc || len <= 0)
			return;
		const NormalizedFix norm = DelimiterNormalizer::normalize(std::string_view(doc, static_cast<size_t>(len)));
		if (norm.confidence == DetectionConfidence::None)
		{
			nplx::messageBox("FIX Parser", "No FIX field delimiter detected in this buffer.");
			return;
		}
		if (norm.confidence == DetectionConfidence::Ambiguous
			&& !nplx::askYesNo("FIX Parser", "Delimiter detection is ambiguous. Continue with the best guess?"))
			return;
		const auto bounds = MessageFramer::findBoundaries(norm.canonical);
		if (bounds.empty())
		{
			nplx::messageBox("FIX Parser", "No FIX messages found.");
			return;
		}
		const LRESULT eolMode = h.sci(SCI_GETEOLMODE);
		const char* eol = eolMode == SC_EOL_CRLF ? "\r\n" : eolMode == SC_EOL_CR ? "\r" : "\n";
		std::string out;
		for (size_t i = 0; i < bounds.size(); ++i)
		{
			if (i > 0)
				out += eol;
			out += PrettyPrinter::formatOne(std::string_view(norm.canonical.data() + bounds[i].start, bounds[i].end - bounds[i].start),
				OutputStyle::PipePerLine);
		}
		h.sci(SCI_BEGINUNDOACTION);
		h.sci(SCI_SETTARGETRANGE, 0, len);
		h.sci(SCI_REPLACETARGET, out.size(), reinterpret_cast<LPARAM>(out.c_str()));
		h.sci(SCI_ENDUNDOACTION);
	}

	void cmdTogglePanel() { showPanel(!panelVisible()); }

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Pretty-print and inspect FIX protocol messages.\nGPL-2.0. Dictionaries: QuickFIX (QuickFIX Software License).");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Pretty-print FIX log");
			funcItem[0]._pFunc = cmdPrettyPrint;
			nplx::setItemName(funcItem[1], "Show FIX Parser panel");
			funcItem[1]._pFunc = cmdTogglePanel;
			// 2: a separator
			nplx::setItemName(funcItem[3], "About");
			funcItem[3]._pFunc = cmdAbout;
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				h.sciOn(h.data()._scintillaMainHandle, SCI_SETMOUSEDWELLTIME, kDwellMs);
				h.sciOn(h.data()._scintillaSecondHandle, SCI_SETMOUSEDWELLTIME, kDwellMs);
				break;
			case SCN_DWELLSTART:
				onDwellStart(n);
				break;
			case SCN_DWELLEND:
				h.sci(SCI_CALLTIPCANCEL);
				break;
			case SCN_DOUBLECLICK:
				onDoubleClick(n);
				break;
			case NPPN_FILECLOSED:
				g_docState.erase(static_cast<intptr_t>(n->nmhdr.idFrom));
				break;
			case NPPN_SHUTDOWN:
				g_panel = nullptr;
				g_dictCache.reset();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("FixParser", funcItem, nbFunc, notify, message)
