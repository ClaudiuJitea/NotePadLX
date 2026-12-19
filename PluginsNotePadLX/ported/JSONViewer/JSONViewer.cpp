// JSON Viewer (https://github.com/NPP-JSONViewer/JSON-Viewer), ported to NotePadLX (Linux). MIT License (see LICENSE).
//
// NPLX: the JSON engine is upstream's, unchanged (upstream/: JsonHandler, RapidJsonHandler, TrackingStream with the
// NPP-JSONViewer RapidJSON fork in external/). The Win32 parts are rewritten in Qt with upstream's behaviour:
// JsonViewDlg (a docking dialog with a tree view) is JsonPanel (a QWidget docked with NPPM_DMMREGASDCKDLG);
// SettingsDlg is a QDialog over the same JSONViewer.ini keys; ScintillaEditor and the menu callbacks are below.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <format>
#include <optional>
#include <regex>
#include <string>
#include <variant>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include "Define.h"
#include "JsonHandler.h"
#include "RapidJsonHandler.h"
#include "TreeHandler.h"

#define JSONVIEWER_VERSION "2.2.1.0"

namespace
{
	// upstream Define.h strings, UTF-8
	const char PLUGIN_NAME[] = "JSON Viewer";
	const char TITLE_JSON_PANEL[] = "JSON Viewer";
	const char URL_SOURCE_CODE[] = "https://github.com/NPP-JSONViewer/JSON-Viewer";
	const char URL_REPORT_ISSUE[] = "https://github.com/NPP-JSONViewer/JSON-Viewer/issues/new";
	const char JSON_ROOT[] = "JSON";
	const char JSON_ERROR_TITLE[] = "JSON Viewer: Error";
	const char JSON_INFO_TITLE[] = "JSON Viewer: Information";
	const char JSON_ERR_PARSE[] = "Unable to parse JSON. Please ensure a valid JSON string is selected.";
	const char JSON_ERR_VALIDATE[] = "An error occurred while parsing the JSON. Check the current selection for the potential issue.";
	const char JSON_ERR_VALIDATE_SUCCESS[] = "The JSON appears valid. No errors were found during validation.";
	const char JSON_ERR_SAVE_SETTING[] = "Could not save the settings. Please try again.";
	const char JSON_ERR_MULTI_SELECTION[] = "JSON-Viewer does not currently support multiple selections.";
	const char STR_SRCH_SEARCHING[] = "Searching for: ";
	const char STR_SRCH_NOTFOUND[] = "Not found: ";
	const char STR_SRCH_NOMOREFOUND[] = "No more found: ";

	// ini sections and keys (upstream Define.h)
	const char SEC_FORMATTING[] = "Formatting";
	const char SEC_OTHER[] = "Others";

	bool quiet = false; // tests: NPLX_JSONVIEWER_QUIET=1, no message boxes

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		std::string p = info.dli_fname;
		return p.substr(0, p.find_last_of('/'));
	}

	QIcon icon(const char* name)
	{
		return QIcon(QString::fromStdString(pluginDir() + "/icons/" + name + ".png"));
	}

	void showMessage(const char* title, const std::string& msg, bool error = false)
	{
		if (quiet)
			return;
		nplx::messageBox(title, msg, error);
	}

	// ---- settings (upstream Profile.cpp, through nplx::Settings: <plugins config>/JSONViewer.ini)

	Setting loadSetting()
	{
		nplx::Settings ini("JSONViewer");
		Setting s;
		s.lineEnding = static_cast<LineEnding>(ini.getInt(SEC_FORMATTING, "EOL", static_cast<int>(s.lineEnding)));
		s.lineFormat = static_cast<LineFormat>(ini.getInt(SEC_FORMATTING, "LINE_FORMATTING", static_cast<int>(s.lineFormat)));
		s.indent.style = static_cast<IndentStyle>(ini.getInt(SEC_FORMATTING, "INDENTATION", static_cast<int>(s.indent.style)));
		s.indent.len = static_cast<unsigned>(ini.getInt(SEC_FORMATTING, "INDENTATION_COUNT", static_cast<int>(s.indent.len)));
		s.bFollowCurrentTab = ini.getBool(SEC_OTHER, "FOLLOW_TAB", s.bFollowCurrentTab);
		s.nTreeZoom = ini.getInt(SEC_OTHER, "TREE_ZOOM_LEVEL", s.nTreeZoom);
		s.bAutoFormat = ini.getBool(SEC_OTHER, "AUTO_FORMAT", s.bAutoFormat);
		s.bUseJsonHighlight = ini.getBool(SEC_OTHER, "USE_JSON_HIGHLIGHT", s.bUseJsonHighlight);
		s.parseOptions.bIgnoreComment = ini.getBool(SEC_OTHER, "IGNORE_COMMENT", s.parseOptions.bIgnoreComment);
		s.parseOptions.bIgnoreTrailingComma = ini.getBool(SEC_OTHER, "IGNORE_TRAILLING_COMMA", s.parseOptions.bIgnoreTrailingComma);
		s.parseOptions.bReplaceUndefined = ini.getBool(SEC_OTHER, "REPLACE_VALUE_UNDEFINED", s.parseOptions.bReplaceUndefined);
		return s;
	}

	bool saveSetting(const Setting& s)
	{
		nplx::Settings ini("JSONViewer");
		ini.setInt(SEC_FORMATTING, "EOL", static_cast<int>(s.lineEnding));
		ini.setInt(SEC_FORMATTING, "LINE_FORMATTING", static_cast<int>(s.lineFormat));
		ini.setInt(SEC_FORMATTING, "INDENTATION", static_cast<int>(s.indent.style));
		ini.setInt(SEC_FORMATTING, "INDENTATION_COUNT", static_cast<int>(s.indent.len));
		ini.setBool(SEC_OTHER, "FOLLOW_TAB", s.bFollowCurrentTab);
		ini.setInt(SEC_OTHER, "TREE_ZOOM_LEVEL", s.nTreeZoom);
		ini.setBool(SEC_OTHER, "AUTO_FORMAT", s.bAutoFormat);
		ini.setBool(SEC_OTHER, "USE_JSON_HIGHLIGHT", s.bUseJsonHighlight);
		ini.setBool(SEC_OTHER, "IGNORE_COMMENT", s.parseOptions.bIgnoreComment);
		ini.setBool(SEC_OTHER, "IGNORE_TRAILLING_COMMA", s.parseOptions.bIgnoreTrailingComma);
		ini.setBool(SEC_OTHER, "REPLACE_VALUE_UNDEFINED", s.parseOptions.bReplaceUndefined);
		return ini.save();
	}

	Setting setting;

	// ---- upstream ScintillaEditor

	enum class ScintillaCode { Unknown, Success, NotInitialized, MultiLineSelection };
	using ScintillaData = std::variant<std::string, ScintillaCode>;

	class ScintillaEditor
	{
	public:
		void RefreshViewHandle() { m_view = nplx::host().currentView(); }

		ScintillaData GetJsonText()
		{
			if (!m_view)
				return ScintillaCode::NotInitialized;
			if (sci(SCI_GETSELECTIONS) > 1) // Multi selection is not supported
				return ScintillaCode::MultiLineSelection;

			RefreshSelectionPos();
			// Get only selected text if any else select all text
			if (m_nEndPos == m_nStartPos)
			{
				const Sci_Position len = sci(SCI_GETLENGTH);
				sci(SCI_SETSELECTIONSTART, 0);
				sci(SCI_SETSELECTIONEND, len);
			}
			std::string text(static_cast<size_t>(sci(SCI_GETSELTEXT, 0, 0)) + 1, '\0');
			sci(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(text.data()));
			text.resize(std::strlen(text.c_str()));
			RefreshSelectionPos();
			return text;
		}

		void SetLangAsJson() const { nplx::host().npp(NPPM_SETCURRENTLANGTYPE, 0, L_JSON); }

		bool IsJsonFile() const
		{
			int languageType = 0;
			nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&languageType));
			if (languageType == L_JSON)
				return true;
			// upstream: .jsonc files are json5 in langs.xml, accepted; real .json5 files are not
			if (languageType == L_JSON5)
			{
				std::string path = nplx::host().currentPath();
				std::transform(path.begin(), path.end(), path.begin(), ::tolower);
				return path.ends_with(".jsonc");
			}
			return false;
		}

		void ReplaceSelection(const std::string& text) const
		{
			sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.c_str()));
			MakeSelection(m_nStartPos, m_nStartPos + text.length()); // Restore the selection
		}

		void MakeSelection(size_t start, size_t end) const { sci(SCI_SETSEL, start, static_cast<LPARAM>(end)); }
		size_t GetSelectionStart() const { return m_nStartPos; }
		unsigned GetEOL() const { return static_cast<unsigned>(sci(SCI_GETEOLMODE)); }

		std::tuple<char, unsigned> GetIndent() const
		{
			const bool useTabs = sci(SCI_GETUSETABS) != 0;
			return { useTabs ? '\t' : ' ', useTabs ? 1u : static_cast<unsigned>(sci(SCI_GETTABWIDTH)) };
		}

		void RefreshSelectionPos()
		{
			m_nStartPos = static_cast<size_t>(sci(SCI_GETSELECTIONSTART));
			m_nEndPos = static_cast<size_t>(sci(SCI_GETSELECTIONEND));
			if (m_nEndPos < m_nStartPos)
				std::swap(m_nStartPos, m_nEndPos);
			m_nStartLine = static_cast<size_t>(sci(SCI_LINEFROMPOSITION, m_nStartPos));
		}

		void GoToLine(size_t nLineToGo) const { sci(SCI_GOTOLINE, m_nStartLine + nLineToGo); }

		void GoToPosition(size_t nLineToGo, size_t nColumnIndex, size_t nWordLen) const
		{
			const size_t lineStartPos = static_cast<size_t>(sci(SCI_POSITIONFROMLINE, m_nStartLine + nLineToGo));
			const size_t targetPos = lineStartPos + nColumnIndex;
			sci(SCI_GOTOPOS, targetPos);
			MakeSelection(targetPos, targetPos + nWordLen);
		}

	private:
		LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) const { return nplx::host().sciOn(m_view, msg, w, l); }

		NppHandle m_view = nullptr;
		size_t m_nStartLine = 0;
		size_t m_nStartPos = 0;
		size_t m_nEndPos = 0;
	};

	ScintillaEditor editor;

	// ---- the panel (upstream JsonViewDlg)

	constexpr int PosRole = Qt::UserRole; // QVariantList{line, column, keyLength}

	class JsonPanel : public QWidget, public TreeHandler
	{
	public:
		enum class eMethod { FormatJson, GetCompressedJson, ParseJson, ValidateJson, SortJsonByKey };

		JsonPanel()
		{
			setObjectName(QStringLiteral("JSONViewerPanel"));
			auto* bar = new QHBoxLayout;
			bar->setContentsMargins(0, 0, 0, 0);
			auto addButton = [this, bar](const char* iconName, const QString& tip, auto slot) {
				auto* b = new QToolButton;
				b->setIcon(icon(iconName));
				b->setToolTip(tip);
				b->setAutoRaise(true);
				connect(b, &QToolButton::clicked, this, slot);
				bar->addWidget(b);
				return b;
			};
			m_refresh = addButton("refresh", QStringLiteral("Refresh JSON tree"), [this]() { DrawJsonTree(); });
			m_validate = addButton("validate", QStringLiteral("Validate JSON to detect any errors"), [this]() { ValidateJson(); });
			m_format = addButton("format", QStringLiteral("Format JSON to beautify it"), [this]() { FormatJson(); });
			m_search = new QLineEdit;
			m_search->setPlaceholderText(QStringLiteral("Search in JSON"));
			m_search->setClearButtonEnabled(true);
			connect(m_search, &QLineEdit::returnPressed, this, [this]() { SearchInTree(); });
			bar->addWidget(m_search, 1);
			m_searchBtn = addButton("search", QStringLiteral("Search in JSON"), [this]() { SearchInTree(); });

			m_tree = new QTreeWidget;
			m_tree->setHeaderHidden(true);
			m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
			m_tree->setUniformRowHeights(true);
			m_tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
			m_tree->header()->setStretchLastSection(false);
			connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur) {
				if (!cur || m_populating)
					return;
				UpdateNodePath(cur);
				if (const auto pos = nodePosition(cur))
					editor.GoToLine(pos->nLine);
			});
			connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
				if (const auto pos = nodePosition(item))
					editor.GoToPosition(pos->nLine, pos->nColumn, pos->nKeyLength);
			});
			connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& p) { ShowContextMenu(p); });
			applyZoom();

			m_path = new QLineEdit;
			m_path->setReadOnly(true);

			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			layout->addLayout(bar);
			layout->addWidget(m_tree, 1);
			layout->addWidget(m_path);
		}

		QTreeWidget* tree() const { return m_tree; }
		QString nodePath() const { return m_path->text(); }
		void setSearchText(const QString& s) { m_search->setText(s); }

		void applyZoom()
		{
			QFont f = QApplication::font();
			f.setPointSizeF(f.pointSizeF() * std::clamp(setting.nTreeZoom, 80, 250) / 100.0);
			m_tree->setFont(f);
		}

		// upstream JsonViewDlg::FormatJson / CompressJson / SortJsonByKey
		template <typename Fn>
		void transform(eMethod method, Fn fn)
		{
			editor.RefreshViewHandle();
			const auto selectedData = editor.GetJsonText();
			const auto selectedText = IsSelectionValidJson(selectedData);
			if (!selectedText.has_value() || selectedText.value().empty())
			{
				showMessage(JSON_INFO_TITLE, IsMultiSelection(selectedData) ? JSON_ERR_MULTI_SELECTION : JSON_ERR_PARSE);
				return;
			}

			Result res = fn(selectedText.value());
			if (res)
			{
				editor.ReplaceSelection(*res);
				HighlightAsJson();
			}
			else
			{
				if (CheckForTokenUndefined(method, selectedText.value(), res, nullptr))
					return;
				ReportError(res.error());
			}
			ReDrawJsonTree();
		}

		void FormatJson()
		{
			editor.RefreshViewHandle();
			auto [le, lf, indentChar, indentLen] = GetFormatSetting();
			transform(eMethod::FormatJson, [&](const std::string& t) {
				return JsonHandler(setting.parseOptions).FormatJson(t, le, lf, indentChar, indentLen);
			});
		}

		void FormatJsonLines()
		{
			editor.RefreshViewHandle();
			const auto selectedData = editor.GetJsonText();
			const auto selectedText = IsSelectionValidJson(selectedData);
			if (!selectedText.has_value() || selectedText.value().empty())
			{
				showMessage(JSON_INFO_TITLE, IsMultiSelection(selectedData) ? JSON_ERR_MULTI_SELECTION : JSON_ERR_PARSE);
				return;
			}
			auto [le, lf, indentChar, indentLen] = GetFormatSetting();
			const Result res = JsonHandler(setting.parseOptions).FormatJsonLines(selectedText.value(), le, lf, indentChar, indentLen);
			if (res)
			{
				editor.ReplaceSelection(*res);
				HighlightAsJson();
			}
			else
				ReportError(res.error());
			// upstream: the tree viewer accepts a single JSON document, it is not redrawn
		}

		void CompressJson()
		{
			transform(eMethod::GetCompressedJson, [&](const std::string& t) { return JsonHandler(setting.parseOptions).GetCompressedJson(t); });
		}

		void SortJsonByKey()
		{
			editor.RefreshViewHandle();
			auto [le, lf, indentChar, indentLen] = GetFormatSetting();
			transform(eMethod::SortJsonByKey, [&](const std::string& t) {
				return JsonHandler(setting.parseOptions).SortJsonByKey(t, le, lf, indentChar, indentLen);
			});
		}

		void ValidateJson()
		{
			editor.RefreshViewHandle();
			const auto selectedData = editor.GetJsonText();
			const auto selectedText = IsSelectionValidJson(selectedData);
			if (!selectedText.has_value() || selectedText.value().empty())
			{
				showMessage(JSON_INFO_TITLE, IsMultiSelection(selectedData) ? JSON_ERR_MULTI_SELECTION : JSON_ERR_PARSE);
				return;
			}

			Result res = JsonHandler(setting.parseOptions).ValidateJson(selectedText.value());
			if (res)
				showMessage(JSON_INFO_TITLE, JSON_ERR_VALIDATE_SUCCESS);
			else
			{
				if (CheckForTokenUndefined(eMethod::ValidateJson, selectedText.value(), res, nullptr))
				{
					showMessage(JSON_INFO_TITLE, JSON_ERR_VALIDATE_SUCCESS);
					return;
				}
				ReportError(res.error());
			}
			DrawJsonTree();
		}

		void DrawJsonTree()
		{
			setControlsEnabled(false);
			m_populating = true;
			m_tree->clear();
			auto* rootNode = new QTreeWidgetItem(m_tree, { QString::fromLatin1(JSON_ROOT) });

			editor.RefreshViewHandle();
			const auto selectedData = editor.GetJsonText();
			const auto selectedText = IsSelectionValidJson(selectedData);
			std::optional<std::string> error;
			if (!selectedText.has_value() || selectedText.value().empty())
			{
				new QTreeWidgetItem(rootNode, { QString::fromLatin1(JSON_ERR_PARSE) });
				if (IsMultiSelection(selectedData))
					error = JSON_ERR_MULTI_SELECTION;
			}
			else
			{
				error = PopulateTreeUsingSax(rootNode, selectedText.value());
				if (error && !m_nppReady && rootNode->childCount() == 0)
				{
					// upstream: on the first launch, an unparsable document (maybe not JSON at all) is not an error
					new QTreeWidgetItem(rootNode, { QString::fromLatin1(JSON_ERR_VALIDATE) });
					error.reset();
				}
			}
			rootNode->setExpanded(true);
			m_populating = false;
			setControlsEnabled(true);
			if (error)
				showMessage(JSON_ERROR_TITLE, *error, true);
		}

		void ReDrawJsonTree(bool bForce = false)
		{
			if (bForce || isVisible())
				DrawJsonTree();
		}

		void HandleTabActivated()
		{
			if (!isVisible())
				return;
			editor.RefreshViewHandle();
			if (editor.IsJsonFile())
			{
				if (setting.bFollowCurrentTab)
					DrawJsonTree();
				if (setting.bAutoFormat)
					FormatJson();
			}
		}

		void setNppReady() { m_nppReady = true; }

		// TreeHandler
		HTREEITEM InsertToTree(HTREEITEM parent, const std::string& text) override
		{
			return new QTreeWidgetItem(static_cast<QTreeWidgetItem*>(parent), { QString::fromStdString(text) });
		}

		HTREEITEM InsertToTree(HTREEITEM parent, const std::string& text, const Position& pos) override
		{
			auto* item = new QTreeWidgetItem(static_cast<QTreeWidgetItem*>(parent), { QString::fromStdString(text) });
			item->setData(0, PosRole, QVariantList{ qulonglong(pos.nLine), qulonglong(pos.nColumn), qulonglong(pos.nKeyLength) });
			return item;
		}

		void AppendNodeCount(HTREEITEM node, unsigned elementCount, bool bArray) override
		{
			auto* item = static_cast<QTreeWidgetItem*>(node);
			if (!item)
				return;
			item->setText(0, item->text(0) + (bArray ? QStringLiteral(" [%1]") : QStringLiteral(" {%1}")).arg(elementCount));
		}

		// upstream TreeViewCtrl::GetNodeName / GetNodeKey / GetNodeValue / GetNodePath
		static QString nodeName(QTreeWidgetItem* item, bool removeTrailingCount)
		{
			QString s = item->text(0);
			if (removeTrailingCount && item->childCount() > 0 && (s.endsWith(QLatin1Char('}')) || s.endsWith(QLatin1Char(']'))))
			{
				const QChar open = s.endsWith(QLatin1Char('}')) ? QLatin1Char('{') : QLatin1Char('[');
				const qsizetype at = s.lastIndexOf(open);
				if (at > 0)
					s.truncate(at - 1); // the count and its space
			}
			return s;
		}

		static QString nodeKey(QTreeWidgetItem* item)
		{
			const QString s = nodeName(item, true);
			const qsizetype pos = s.indexOf(QStringLiteral(" : "));
			return pos >= 0 ? s.left(pos) : s;
		}

		static QString nodeValue(QTreeWidgetItem* item)
		{
			const QString s = nodeName(item, true);
			const qsizetype pos = s.indexOf(QStringLiteral(" : "));
			return pos >= 0 ? s.mid(pos + 3) : s;
		}

		static QString nodePathOf(QTreeWidgetItem* item)
		{
			QString path;
			bool bArray = false;
			for (QTreeWidgetItem* travel = item; travel; travel = travel->parent())
			{
				QString key = nodeKey(travel);
				if (key.isEmpty())
					continue;
				if (key.startsWith(QLatin1Char('"')))
					key.remove(0, 1);
				if (key.endsWith(QLatin1Char('"')))
					key.chop(1);
				QString separator = QStringLiteral(".");
				if (key.startsWith(QLatin1Char('[')))
				{
					bArray = true;
					path = key + separator + path;
				}
				else
				{
					if (bArray)
					{
						bArray = false;
						separator.clear();
					}
					path = key + separator + path;
				}
			}
			if (!path.isEmpty())
				path.chop(1); // the trailing dot
			return path;
		}

		void SearchInTree()
		{
			const QString itemToSearch = m_search->text();
			m_path->setText(QString::fromLatin1(STR_SRCH_SEARCHING) + itemToSearch);

			// the items in tree order (upstream TreeViewCtrl::NextItem)
			QList<QTreeWidgetItem*> items;
			for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
				items << *it;
			if (items.size() <= 1 || items[1]->text(0) == QLatin1String(JSON_ERR_PARSE))
			{
				m_path->setText(QString::fromLatin1(STR_SRCH_NOTFOUND) + itemToSearch);
				return;
			}

			if (m_previousSearch != itemToSearch)
			{
				m_previousSearch = itemToSearch;
				m_nextIndex = 1;
				m_foundCount = 0;
			}
			else if (++m_nextIndex >= items.size())
			{
				m_nextIndex = 1;
				m_foundCount = 0;
			}

			for (; m_nextIndex < items.size(); ++m_nextIndex)
			{
				QTreeWidgetItem* node = items[m_nextIndex];
				const QString text = nodeName(node, true);
				const QString key = nodeKey(node);
				const QString val = nodeValue(node);
				const bool isIndex = key.startsWith(QLatin1Char('[')) && key.endsWith(QLatin1Char(']'));

				// upstream: search the value unless it only repeats the key of an array element
				bool shouldSearch = (key != val) || (key == val && key != text) || (key == val && key == text && !isIndex);
				bool bFound = shouldSearch && val.contains(itemToSearch, Qt::CaseInsensitive);
				if (!bFound && !isIndex)
					bFound = key.contains(itemToSearch, Qt::CaseInsensitive);
				if (bFound)
				{
					UpdateNodePath(node);
					m_populating = true; // select without moving the editor
					m_tree->setCurrentItem(node);
					m_tree->scrollToItem(node);
					m_populating = false;
					++m_foundCount;
					return;
				}
			}
			m_path->setText(QString::fromLatin1(m_foundCount ? STR_SRCH_NOMOREFOUND : STR_SRCH_NOTFOUND) + itemToSearch);
		}

	private:
		std::optional<Position> nodePosition(QTreeWidgetItem* item) const
		{
			const QVariantList v = item->data(0, PosRole).toList();
			if (v.size() != 3)
				return std::nullopt;
			return Position{ v[0].toULongLong(), v[1].toULongLong(), v[2].toULongLong() };
		}

		void UpdateNodePath(QTreeWidgetItem* item) { m_path->setText(nodePathOf(item)); }

		void setControlsEnabled(bool on)
		{
			for (QWidget* w : { static_cast<QWidget*>(m_refresh), static_cast<QWidget*>(m_validate), static_cast<QWidget*>(m_format),
					 static_cast<QWidget*>(m_searchBtn), static_cast<QWidget*>(m_search) })
				w->setEnabled(on);
		}

		static bool IsMultiSelection(const ScintillaData& d)
		{
			return std::holds_alternative<ScintillaCode>(d) && std::get<ScintillaCode>(d) == ScintillaCode::MultiLineSelection;
		}

		static std::optional<std::string> IsSelectionValidJson(const ScintillaData& d)
		{
			if (std::holds_alternative<std::string>(d))
				return std::get<std::string>(d);
			return std::nullopt;
		}

		void HighlightAsJson(bool bForcefully = false) const
		{
			if (bForcefully || setting.bUseJsonHighlight)
				editor.SetLangAsJson();
		}

		std::optional<std::string> PopulateTreeUsingSax(QTreeWidgetItem* tree_root, const std::string& jsonText)
		{
			auto pTS = std::make_shared<TrackingStream>(jsonText);
			RapidJsonHandler handler(this, tree_root, pTS);
			rapidjson::StringBuffer sb;

			Result res = JsonHandler(setting.parseOptions).ParseJson<flgBaseReader>(jsonText, sb, handler, pTS);
			if (!res)
			{
				if (CheckForTokenUndefined(eMethod::ParseJson, jsonText, res, tree_root))
					return std::nullopt;
				if (jsonText.empty())
					return std::string(JSON_ERR_PARSE);

				// Mark the error position
				const size_t errPosition = editor.GetSelectionStart() + static_cast<size_t>(res.error().position);
				editor.MakeSelection(errPosition, errPosition + 1);
				return std::string(JSON_ERR_VALIDATE) + std::format("\n\nError: ({} : {})", res.error().code, res.error().message);
			}
			HighlightAsJson();
			return std::nullopt;
		}

		bool CheckForTokenUndefined(eMethod method, std::string selectedText, Result& res, QTreeWidgetItem* tree_root)
		{
			auto [le, lf, indentChar, indentLen] = GetFormatSetting();
			if (!setting.parseOptions.bReplaceUndefined)
				return false;

			auto text = selectedText.substr(static_cast<size_t>(res.error().position), 9);
			std::transform(text.begin(), text.end(), text.begin(), ::tolower);
			if (text != "undefined")
				return false;
			try
			{
				std::regex regex("([:\\[,])([\\s]*?)undefined([\\s,}]*?)", std::regex_constants::icase);
				text = std::regex_replace(selectedText, regex, "$1$2null");
				switch (method)
				{
					case eMethod::FormatJson:
						res = JsonHandler(setting.parseOptions).FormatJson(text, le, lf, indentChar, indentLen);
						break;
					case eMethod::GetCompressedJson:
						res = JsonHandler(setting.parseOptions).GetCompressedJson(text);
						break;
					case eMethod::ParseJson:
					{
						RapidJsonHandler handler(this, tree_root);
						rapidjson::StringBuffer sb;
						res = JsonHandler(setting.parseOptions).ParseJson<flgBaseReader>(text, sb, handler);
						break;
					}
					case eMethod::ValidateJson:
						res = JsonHandler(setting.parseOptions).ValidateJson(text);
						break;
					case eMethod::SortJsonByKey:
						res = JsonHandler(setting.parseOptions).SortJsonByKey(text, le, lf, indentChar, indentLen);
						break;
				}
				if (res)
				{
					const bool bShouldReplace = method == eMethod::ParseJson || method == eMethod::ValidateJson || method == eMethod::SortJsonByKey;
					editor.ReplaceSelection(bShouldReplace ? text : *res);
					HighlightAsJson();
					return true;
				}
				editor.ReplaceSelection(text);
				editor.MakeSelection(editor.GetSelectionStart(), text.length());
				editor.RefreshSelectionPos();
			}
			catch (const std::exception&)
			{
			}
			return false;
		}

		void ReportError(const JsonError& error)
		{
			// upstream: select the error position and tell why
			const size_t errPosition = editor.GetSelectionStart() + static_cast<size_t>(error.position);
			editor.MakeSelection(errPosition, errPosition + 1);
			showMessage(JSON_ERROR_TITLE, std::string(JSON_ERR_VALIDATE) + std::format("\n\nError: ({} : {})", error.code, error.message), true);
		}

		std::tuple<LE, LF, char, unsigned> GetFormatSetting() const
		{
			LE le = LE::kCrLf;
			const LF lf = static_cast<LF>(setting.lineFormat);
			switch (setting.lineEnding)
			{
				case LineEnding::WINDOWS: le = LE::kCrLf; break;
				case LineEnding::UNIX: le = LE::kLf; break;
				case LineEnding::MAC: le = LE::kCr; break;
				case LineEnding::AUTO:
				default:
					switch (editor.GetEOL())
					{
						case SC_EOL_CRLF: le = LE::kCrLf; break;
						case SC_EOL_CR: le = LE::kCr; break;
						default: le = LE::kLf; break;
					}
			}

			char indentChar = ' ';
			unsigned indentLen = 0;
			switch (setting.indent.style)
			{
				case IndentStyle::TAB:
					indentChar = '\t';
					indentLen = 1;
					break;
				case IndentStyle::SPACE:
					indentChar = ' ';
					indentLen = setting.indent.len;
					break;
				case IndentStyle::AUTO:
				default:
					std::tie(indentChar, indentLen) = editor.GetIndent();
					break;
			}
			return { le, lf, indentChar, indentLen };
		}

		void ShowContextMenu(const QPoint& p)
		{
			QTreeWidgetItem* item = m_tree->itemAt(p);
			if (!item)
				return;
			m_tree->setCurrentItem(item);
			UpdateNodePath(item);
			const bool isRoot = !item->parent();
			const bool hasChild = item->childCount() > 0;

			QMenu menu(this);
			QAction* copy = menu.addAction(QStringLiteral("Copy"));
			menu.addSeparator();
			QAction* copyName = menu.addAction(QStringLiteral("Copy name"));
			QAction* copyValue = menu.addAction(QStringLiteral("Copy value"));
			QAction* copyPath = menu.addAction(QStringLiteral("Copy path"));
			menu.addSeparator();
			QAction* expand = menu.addAction(QStringLiteral("Expand all"));
			QAction* collapse = menu.addAction(QStringLiteral("Collapse all"));
			copyName->setEnabled(!isRoot && !hasChild);
			copyValue->setEnabled(!isRoot && !hasChild);
			copyPath->setEnabled(!isRoot);
			expand->setEnabled(hasChild);
			collapse->setEnabled(hasChild);

			QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(p));
			if (chosen == copy)
				QApplication::clipboard()->setText(nodeName(item, true));
			else if (chosen == copyName)
				QApplication::clipboard()->setText(nodeKey(item));
			else if (chosen == copyValue)
				QApplication::clipboard()->setText(nodeValue(item));
			else if (chosen == copyPath)
				QApplication::clipboard()->setText(nodePathOf(item));
			else if (chosen == expand)
				item->setExpanded(true), m_tree->expandRecursively(m_tree->indexFromItem(item));
			else if (chosen == collapse)
				collapseRecursively(item);
		}

		static void collapseRecursively(QTreeWidgetItem* item)
		{
			for (int i = 0; i < item->childCount(); ++i)
				collapseRecursively(item->child(i));
			if (item->parent()) // upstream keeps the root open
				item->setExpanded(false);
		}

		QToolButton* m_refresh = nullptr;
		QToolButton* m_validate = nullptr;
		QToolButton* m_format = nullptr;
		QToolButton* m_searchBtn = nullptr;
		QLineEdit* m_search = nullptr;
		QTreeWidget* m_tree = nullptr;
		QLineEdit* m_path = nullptr;
		bool m_populating = false;
		bool m_nppReady = false;
		QString m_previousSearch;
		int m_nextIndex = 1;
		int m_foundCount = 0;
	};

	JsonPanel* panel = nullptr;
	bool panelRegistered = false;
	bool nppReady = false;
	bool aboutToClose = false;

	enum CallBackID { SHOW_DOC_PANEL = 0, FORMAT, FORMAT_LINES, COMPRESS, SORT_BY_KEY, SEP_1, SETTING, ABOUT, COUNT };
	FuncItem funcItems[COUNT];
	ShortcutKey shortcuts[COUNT];

	JsonPanel* ensurePanel()
	{
		if (!panel)
		{
			setting = loadSetting();
			panel = new JsonPanel;
			if (nppReady)
				panel->setNppReady();
		}
		return panel;
	}

	void ShowJsonDlg()
	{
		JsonPanel* p = ensurePanel();
		const nplx::Host& h = nplx::host();
		if (!panelRegistered)
		{
			static const std::string iconPath = pluginDir() + "/icons/icon.png";
			DockedWidgetData data;
			data.hClient = p;
			data.pszName = TITLE_JSON_PANEL;
			data.dlgID = SHOW_DOC_PANEL;
			data.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			data.pszIconTab = iconPath.c_str();
			data.pszModuleName = "JSONViewer.so";
			h.npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			panelRegistered = true;
		}
		const bool show = !p->isVisible();
		h.npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(p));
		h.setMenuCheck(funcItems[SHOW_DOC_PANEL], show);
		if (show)
			p->DrawJsonTree();
	}

	void FormatJson() { ensurePanel()->FormatJson(); }
	void FormatJsonLines() { ensurePanel()->FormatJsonLines(); }
	void CompressJson() { ensurePanel()->CompressJson(); }
	void SortJsonByKey() { ensurePanel()->SortJsonByKey(); }

	// upstream SettingsDlg
	void OpenSettingDlg()
	{
		ensurePanel();
		QDialog dlg(QApplication::activeWindow());
		dlg.setWindowTitle(QStringLiteral("JSON Viewer Settings"));

		auto* eol = new QComboBox;
		eol->addItems({ QStringLiteral("Auto detect"), QStringLiteral("Windows (CR LF)"), QStringLiteral("Unix (LF)"), QStringLiteral("Mac (CR)") });
		eol->setCurrentIndex(static_cast<int>(setting.lineEnding));
		auto* lineFormat = new QComboBox;
		lineFormat->addItems({ QStringLiteral("Default"), QStringLiteral("Single line arrays") });
		lineFormat->setCurrentIndex(static_cast<int>(setting.lineFormat));
		auto* indent = new QComboBox;
		indent->addItems({ QStringLiteral("Auto detect"), QStringLiteral("Tab"), QStringLiteral("Space") });
		indent->setCurrentIndex(static_cast<int>(setting.indent.style));
		auto* indentCount = new QSpinBox;
		indentCount->setRange(1, 16);
		indentCount->setValue(static_cast<int>(setting.indent.len));
		indentCount->setEnabled(setting.indent.style == IndentStyle::SPACE);
		QObject::connect(indent, &QComboBox::currentIndexChanged, indentCount, [indentCount](int i) { indentCount->setEnabled(i == 2); });

		auto* fmt = new QGroupBox(QStringLiteral("Formatting"));
		auto* fmtForm = new QFormLayout(fmt);
		fmtForm->addRow(QStringLiteral("Line ending:"), eol);
		fmtForm->addRow(QStringLiteral("Line format:"), lineFormat);
		fmtForm->addRow(QStringLiteral("Indentation:"), indent);
		fmtForm->addRow(QStringLiteral("Indentation count:"), indentCount);

		auto* followTab = new QCheckBox(QStringLiteral("Follow the current tab if it is a JSON file"));
		auto* autoFormat = new QCheckBox(QStringLiteral("Format JSON automatically when a JSON file is opened"));
		auto* highlight = new QCheckBox(QStringLiteral("Use JSON highlighting"));
		auto* ignoreComment = new QCheckBox(QStringLiteral("Ignore comments in JSON"));
		auto* ignoreComma = new QCheckBox(QStringLiteral("Ignore trailing commas in JSON"));
		auto* replaceUndefined = new QCheckBox(QStringLiteral("Replace the value 'undefined' with 'null'"));
		auto* zoom = new QSpinBox;
		zoom->setRange(80, 250);
		zoom->setSuffix(QStringLiteral(" %"));
		zoom->setValue(setting.nTreeZoom);
		followTab->setChecked(setting.bFollowCurrentTab);
		autoFormat->setChecked(setting.bAutoFormat);
		highlight->setChecked(setting.bUseJsonHighlight);
		ignoreComment->setChecked(setting.parseOptions.bIgnoreComment);
		ignoreComma->setChecked(setting.parseOptions.bIgnoreTrailingComma);
		replaceUndefined->setChecked(setting.parseOptions.bReplaceUndefined);

		auto* other = new QGroupBox(QStringLiteral("Others"));
		auto* otherLayout = new QVBoxLayout(other);
		for (QWidget* w : { static_cast<QWidget*>(followTab), static_cast<QWidget*>(autoFormat), static_cast<QWidget*>(highlight),
				 static_cast<QWidget*>(ignoreComment), static_cast<QWidget*>(ignoreComma), static_cast<QWidget*>(replaceUndefined) })
			otherLayout->addWidget(w);
		auto* zoomRow = new QHBoxLayout;
		zoomRow->addWidget(new QLabel(QStringLiteral("Tree font size:")));
		zoomRow->addWidget(zoom);
		zoomRow->addStretch(1);
		otherLayout->addLayout(zoomRow);

		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(fmt);
		layout->addWidget(other);
		layout->addWidget(buttons);

		nplx::host().setMenuCheck(funcItems[SETTING], true);
		if (dlg.exec() == QDialog::Accepted)
		{
			setting.lineEnding = static_cast<LineEnding>(eol->currentIndex());
			setting.lineFormat = static_cast<LineFormat>(lineFormat->currentIndex());
			setting.indent.style = static_cast<IndentStyle>(indent->currentIndex());
			setting.indent.len = static_cast<unsigned>(indentCount->value());
			setting.bFollowCurrentTab = followTab->isChecked();
			setting.bAutoFormat = autoFormat->isChecked();
			setting.bUseJsonHighlight = highlight->isChecked();
			setting.parseOptions.bIgnoreComment = ignoreComment->isChecked();
			setting.parseOptions.bIgnoreTrailingComma = ignoreComma->isChecked();
			setting.parseOptions.bReplaceUndefined = replaceUndefined->isChecked();
			setting.nTreeZoom = zoom->value();
			if (!saveSetting(setting))
				showMessage(JSON_ERROR_TITLE, JSON_ERR_SAVE_SETTING, true);
			panel->applyZoom();
		}
		nplx::host().setMenuCheck(funcItems[SETTING], false);
	}

	void ShowAboutDlg()
	{
		QMessageBox box(QApplication::activeWindow());
		box.setWindowTitle(QStringLiteral("About JSON Viewer"));
		box.setIconPixmap(icon("icon").pixmap(48, 48));
		box.setTextFormat(Qt::RichText);
		box.setText(QStringLiteral("<b>JSON Viewer</b><br>Version: " JSONVIEWER_VERSION "<br><br>"
			"Source code: <a href=\"%1\">%1</a><br>Report an issue: <a href=\"%2\">%2</a><br><br>"
			"MIT License. Ported to NotePadLX.").arg(QLatin1String(URL_SOURCE_CODE), QLatin1String(URL_REPORT_ISSUE)));
		box.exec();
	}

	void setItem(int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* sk = nullptr)
	{
		nplx::setItemName(funcItems[i], name);
		funcItems[i]._pFunc = fn;
		funcItems[i]._pShKey = sk;
	}

	struct Init
	{
		Init()
		{
			quiet = qEnvironmentVariableIntValue("NPLX_JSONVIEWER_QUIET") == 1;
			// upstream shortcuts: Ctrl+Alt+Shift+J / M / C / K
			shortcuts[SHOW_DOC_PANEL] = { true, true, true, 'J' };
			shortcuts[FORMAT] = { true, true, true, 'M' };
			shortcuts[COMPRESS] = { true, true, true, 'C' };
			shortcuts[SORT_BY_KEY] = { true, true, true, 'K' };
			setItem(SHOW_DOC_PANEL, "Show &JSON Viewer", ShowJsonDlg, &shortcuts[SHOW_DOC_PANEL]);
			setItem(FORMAT, "&Format JSON", FormatJson, &shortcuts[FORMAT]);
			setItem(FORMAT_LINES, "Format JSON &Lines", FormatJsonLines);
			setItem(COMPRESS, "&Compress JSON", CompressJson, &shortcuts[COMPRESS]);
			setItem(SORT_BY_KEY, "Sort by &key (ascending)", SortJsonByKey, &shortcuts[SORT_BY_KEY]);
			// SEP_1: a separator
			setItem(SETTING, "&Settings", OpenSettingDlg);
			setItem(ABOUT, "&About", ShowAboutDlg);
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
			{
				static const std::string iconPath = pluginDir() + "/icons/icon.png";
				toolbarIconsWithDarkMode tb{ nullptr, iconPath.c_str(), iconPath.c_str() };
				nplx::host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, funcItems[SHOW_DOC_PANEL]._cmdID, reinterpret_cast<LPARAM>(&tb));
				break;
			}
			case NPPN_BUFFERACTIVATED:
				if (panel && nppReady && !aboutToClose)
					panel->HandleTabActivated();
				break;
			case NPPN_BEFORESHUTDOWN:
				aboutToClose = true;
				break;
			case NPPN_CANCELSHUTDOWN:
				aboutToClose = false;
				break;
			case NPPN_READY:
				nppReady = true;
				if (panel)
				{
					panel->setNppReady();
					if (panel->isVisible())
						panel->DrawJsonTree();
				}
				break;
			case NPPN_SHUTDOWN:
				panel = nullptr; // NotePadLX owns the docked widget
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM)
	{
		return TRUE;
	}
}

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcItems, COUNT, notify, message)
