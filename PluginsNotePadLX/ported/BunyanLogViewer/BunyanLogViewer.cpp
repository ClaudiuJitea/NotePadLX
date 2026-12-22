// Bunyan Log Viewer for NotePadLX (Linux): an independent implementation of the Notepad++ plugin "Bunyan Log Viewer",
// whose source has no license. No upstream code is used.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// Bunyan (https://github.com/trentm/node-bunyan) writes one JSON object per log line. The preview, docked at the
// bottom, shows the current document's log lines short, as "HH:MM:SS LEVEL: message (method=...) (caseId=...)";
// "Filter Log Levels..." shows only the lines of the checked levels. The document itself is never changed, and the
// preview follows it while it is open (the edits, the tab switches).

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>

#include <array>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	constexpr int nbFunc = 3;
	FuncItem funcItems[nbFunc];

	enum class Mode { Short, LevelFilter };
	Mode g_mode = Mode::Short;
	constexpr std::array<int, 4> kLevels = { 20, 30, 40, 50 };
	constexpr std::array<const char*, 4> kLevelNames = { "DEBUG", "INFO", "WARN", "ERROR" };
	std::array<bool, 4> g_selected = { false, true, false, false };

	QString levelName(int level)
	{
		switch (level)
		{
			case 10: return QStringLiteral("TRACE");
			case 20: return QStringLiteral("DEBUG");
			case 30: return QStringLiteral("INFO");
			case 40: return QStringLiteral("WARN");
			case 50: return QStringLiteral("ERROR");
			case 60: return QStringLiteral("FATAL");
			default: return QString::number(level);
		}
	}

	// the first balanced {...} of the line (a log line may have a prefix, a container's timestamp for instance)
	bool jsonOf(const QString& line, QJsonObject& obj)
	{
		const qsizetype start = line.indexOf('{');
		if (start < 0)
			return false;
		int depth = 0;
		bool inString = false, escaped = false;
		for (qsizetype i = start; i < line.size(); ++i)
		{
			const QChar c = line[i];
			if (inString)
			{
				if (escaped)
					escaped = false;
				else if (c == '\\')
					escaped = true;
				else if (c == '"')
					inString = false;
				continue;
			}
			if (c == '"')
				inString = true;
			else if (c == '{')
				++depth;
			else if (c == '}' && --depth == 0)
			{
				const QJsonDocument doc = QJsonDocument::fromJson(line.mid(start, i - start + 1).toUtf8());
				if (!doc.isObject())
					return false;
				obj = doc.object();
				return obj.value(QLatin1String("level")).isDouble();
			}
		}
		return false;
	}

	QString shortTime(const QString& t)
	{
		const qsizetype sep = t.indexOf('T');
		if (sep >= 0 && sep + 9 <= t.size())
			return t.mid(sep + 1, 8);
		return t.left(8);
	}

	bool shortLine(const QJsonObject& o, QString& out)
	{
		if (!o.value(QLatin1String("msg")).isString())
			return false;
		out.clear();
		const QString time = o.value(QLatin1String("time")).toString();
		if (!time.isEmpty())
			out += shortTime(time) + ' ';
		out += levelName(o.value(QLatin1String("level")).toInt()) + QStringLiteral(": ") + o.value(QLatin1String("msg")).toString();
		const QString method = o.value(QLatin1String("method")).toString();
		if (!method.isEmpty())
			out += QStringLiteral(" (method=%1)").arg(method);
		const QString caseId = o.value(QLatin1String("caseId")).toString();
		if (!caseId.isEmpty())
			out += QStringLiteral(" (caseId=%1)").arg(caseId);
		return true;
	}

	QString buildPreview(const QString& text)
	{
		QString out;
		int matches = 0;
		for (const QString& raw : text.split('\n'))
		{
			QString line = raw;
			if (line.endsWith('\r'))
				line.chop(1);
			QJsonObject o;
			if (!jsonOf(line, o))
				continue;
			QString s;
			if (g_mode == Mode::LevelFilter)
			{
				const int level = o.value(QLatin1String("level")).toInt();
				bool keep = false;
				for (size_t i = 0; i < kLevels.size(); ++i)
					keep = keep || (g_selected[i] && kLevels[i] == level);
				if (!keep)
					continue;
				out += (shortLine(o, s) ? s : line) + '\n';
			}
			else
			{
				if (!shortLine(o, s))
					continue;
				out += s + '\n';
			}
			++matches;
		}
		if (matches)
			return out;
		return g_mode == Mode::LevelFilter
			? QStringLiteral("No Bunyan log lines matched the selected levels.\n\nThis preview refreshes automatically while the window is open.")
			: QStringLiteral("No Bunyan log lines were detected in the current document.\n\nThis preview refreshes automatically while the window is open.");
	}

	QPointer<QPlainTextEdit> g_pane;
	bool g_shown = false;
	QTimer* g_refresh = nullptr;

	void refresh()
	{
		if (!g_pane || !g_shown)
			return;
		const QString preview = buildPreview(QString::fromStdString(nplx::host().text()));
		if (preview != g_pane->toPlainText())
		{
			const int scroll = g_pane->verticalScrollBar()->value();
			const bool atEnd = scroll == g_pane->verticalScrollBar()->maximum();
			g_pane->setPlainText(preview);
			g_pane->verticalScrollBar()->setValue(atEnd ? g_pane->verticalScrollBar()->maximum() : scroll); // follow a growing log
		}
	}

	void scheduleRefresh()
	{
		if (g_refresh && g_shown)
			g_refresh->start();
	}

	void showPane()
	{
		if (!g_pane)
		{
			g_pane = new QPlainTextEdit;
			g_pane->setObjectName(QStringLiteral("BunyanPreview"));
			g_pane->setReadOnly(true);
			g_pane->setLineWrapMode(QPlainTextEdit::NoWrap);
			g_pane->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
			static DockedWidgetData data;
			data.hClient = g_pane;
			data.pszName = "Bunyan Log";
			data.dlgID = 0;
			data.uMask = DWS_DF_CONT_BOTTOM;
			data.pszModuleName = "BunyanLogViewer.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		if (!g_refresh)
		{
			g_refresh = new QTimer;
			g_refresh->setSingleShot(true);
			g_refresh->setInterval(250);
			QObject::connect(g_refresh, &QTimer::timeout, [] { refresh(); });
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_pane.data()));
		g_shown = true;
		refresh();
	}

	void closePreview()
	{
		if (g_pane)
			nplx::host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_pane.data()));
		g_shown = false;
	}

	void toggleShortPreview()
	{
		if (g_shown && g_mode == Mode::Short)
		{
			closePreview();
			return;
		}
		g_mode = Mode::Short;
		showPane();
	}

	void filterLogLevels()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("BunyanLevels"));
		dlg.setWindowTitle(QStringLiteral("Filter Log Levels"));
		auto* layout = new QVBoxLayout(&dlg);
		std::array<QCheckBox*, 4> boxes{};
		for (size_t i = 0; i < boxes.size(); ++i)
		{
			boxes[i] = new QCheckBox(QString::fromLatin1(kLevelNames[i]), &dlg);
			boxes[i]->setObjectName(QString::fromLatin1(kLevelNames[i]));
			boxes[i]->setChecked(g_selected[i]);
			layout->addWidget(boxes[i]);
		}
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		for (size_t i = 0; i < boxes.size(); ++i)
			g_selected[i] = boxes[i]->isChecked();
		g_mode = Mode::LevelFilter;
		showPane();
		refresh();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[0], "Toggle Short Preview");
			funcItems[0]._pFunc = toggleShortPreview;
			nplx::setItemName(funcItems[1], "Filter Log Levels...");
			funcItems[1]._pFunc = filterLogLevels;
			nplx::setItemName(funcItems[2], "Close Preview");
			funcItems[2]._pFunc = closePreview;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case SCN_MODIFIED:
				if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
					scheduleRefresh();
				break;
			case NPPN_BUFFERACTIVATED:
				scheduleRefresh();
				break;
			case NPPN_SHUTDOWN:
				delete g_refresh;
				g_refresh = nullptr;
				g_pane = nullptr;
				g_shown = false;
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Bunyan Log Viewer", funcItems, nbFunc, notify, message)
