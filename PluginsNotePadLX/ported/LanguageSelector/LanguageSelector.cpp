// Language Selector (https://github.com/hassaine-abdellah/npp-language-selector). Copyright (c) 2025 hassaine abdellah.
// MIT License (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp, ported to NotePadLX (Linux) on the plugin kit: the owner-drawn Win32 combo box
// (headers in grey italics, favourites in bold) is a QComboBox with the same items, and the dialogs are Qt dialogs.
// The configuration (LanguageSelector.ini, upstream's key=value lines) and the behaviour are upstream's: the dialog
// shows by itself on a new tab (a document with no extension) when "Auto-show" is on; favourites are pinned on top,
// at most MaxFavorites, the oldest one going first.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 3;
	FuncItem funcItem[nbFunc];
	constexpr int DEFAULT_FAV_LIMIT = 5;
	constexpr bool DEFAULT_AUTO_SHOW = true;
	constexpr int HEADER_FAVORITES = -1000, HEADER_ALL = -1001;

	int g_maxFavorites = DEFAULT_FAV_LIMIT;
	bool g_autoShowOnNewTab = DEFAULT_AUTO_SHOW;
	bool g_isShuttingDown = false;
	bool g_nppReady = false;
	std::vector<UINT_PTR> g_shownBuffers;
	QPointer<QDialog> g_dialog;

	struct Language
	{
		std::string displayName;
		int id;
		bool isFavorite = false;
		time_t favoriteTime = 0;
	};
	std::vector<Language> allLanguages;
	std::vector<int> displayOrder;

	void InitializeLanguages()
	{
		static const struct { const char* name; int id; } table[] = {
		{ "Normal text", L_TEXT },
		{ "PHP", L_PHP },
		{ "C", L_C },
		{ "C++", L_CPP },
		{ "C#", L_CS },
		{ "Objective-C", L_OBJC },
		{ "Java", L_JAVA },
		{ "RC", L_RC },
		{ "HTML", L_HTML },
		{ "XML", L_XML },
		{ "Makefile", L_MAKEFILE },
		{ "Pascal", L_PASCAL },
		{ "Batch", L_BATCH },
		{ "ini", L_INI },
		{ "NFO", L_ASCII },
		{ "udf", L_USER },
		{ "ASP", L_ASP },
		{ "SQL", L_SQL },
		{ "Visual Basic", L_VB },
		{ "Embedded JS", L_JS_EMBEDDED },
		{ "CSS", L_CSS },
		{ "Perl", L_PERL },
		{ "Python", L_PYTHON },
		{ "Lua", L_LUA },
		{ "TeX", L_TEX },
		{ "Fortran free form", L_FORTRAN },
		{ "Shell", L_BASH },
		{ "ActionScript", L_FLASH },
		{ "NSIS", L_NSIS },
		{ "TCL", L_TCL },
		{ "Lisp", L_LISP },
		{ "Scheme", L_SCHEME },
		{ "Assembly", L_ASM },
		{ "Diff", L_DIFF },
		{ "Properties file", L_PROPS },
		{ "PostScript", L_PS },
		{ "Ruby", L_RUBY },
		{ "Smalltalk", L_SMALLTALK },
		{ "VHDL", L_VHDL },
		{ "KiXtart", L_KIX },
		{ "AutoIt", L_AU3 },
		{ "CAML", L_CAML },
		{ "Ada", L_ADA },
		{ "Verilog", L_VERILOG },
		{ "MATLAB", L_MATLAB },
		{ "Haskell", L_HASKELL },
		{ "Inno Setup", L_INNO },
		{ "Internal Search", L_SEARCHRESULT },
		{ "CMake", L_CMAKE },
		{ "YAML", L_YAML },
		{ "COBOL", L_COBOL },
		{ "Gui4Cli", L_GUI4CLI },
		{ "D", L_D },
		{ "PowerShell", L_POWERSHELL },
		{ "R", L_R },
		{ "JSP", L_JSP },
		{ "CoffeeScript", L_COFFEESCRIPT },
		{ "json", L_JSON },
		{ "JavaScript", L_JAVASCRIPT },
		{ "Fortran fixed form", L_FORTRAN_77 },
		{ "BaanC", L_BAANC },
		{ "S-Record", L_SREC },
		{ "Intel HEX", L_IHEX },
		{ "Tektronix extended HEX", L_TEHEX },
		{ "Swift", L_SWIFT },
		{ "ASN.1", L_ASN1 },
		{ "AviSynth", L_AVS },
		{ "BlitzBasic", L_BLITZBASIC },
		{ "PureBasic", L_PUREBASIC },
		{ "FreeBasic", L_FREEBASIC },
		{ "Csound", L_CSOUND },
		{ "Erlang", L_ERLANG },
		{ "ESCRIPT", L_ESCRIPT },
		{ "Forth", L_FORTH },
		{ "LaTeX", L_LATEX },
		{ "MMIXAL", L_MMIXAL },
		{ "Nim", L_NIM },
		{ "Nncrontab", L_NNCRONTAB },
		{ "OScript", L_OSCRIPT },
		{ "REBOL", L_REBOL },
		{ "registry", L_REGISTRY },
		{ "Rust", L_RUST },
		{ "Spice", L_SPICE },
		{ "txt2tags", L_TXT2TAGS },
		{ "Visual Prolog", L_VISUALPROLOG },
		{ "TypeScript", L_TYPESCRIPT },
		{ "json5", L_JSON5 },
		{ "mssql", L_MSSQL },
		{ "GDScript", L_GDSCRIPT },
		{ "Hollywood", L_HOLLYWOOD },
		{ "Go", L_GOLANG },
		{ "Raku", L_RAKU },
		{ "TOML", L_TOML },
		{ "SAS", L_SAS },
		{ "ErrorList", L_ERRORLIST },
		{ "External", L_EXTERNAL },
		};
		allLanguages.clear();
		for (const auto& l : table)
			allLanguages.push_back({ l.name, l.id });
	}

	std::string GetConfigFilePath() { return nplx::host().pluginsConfigDir() + "/LanguageSelector.ini"; }

	int CountFavorites()
	{
		return static_cast<int>(std::count_if(allLanguages.begin(), allLanguages.end(), [](const Language& l) { return l.isFavorite; }));
	}

	int FindOldestFavorite()
	{
		time_t oldestTime = time(nullptr);
		int oldestIndex = -1;
		for (int i = 0; i < static_cast<int>(allLanguages.size()); i++)
			if (allLanguages[i].isFavorite && allLanguages[i].favoriteTime <= oldestTime)
			{
				oldestTime = allLanguages[i].favoriteTime;
				oldestIndex = i;
			}
		return oldestIndex;
	}

	void UpdateDisplayOrder()
	{
		displayOrder.clear();
		std::vector<int> favoriteIndices, regularIndices;
		for (int i = 0; i < static_cast<int>(allLanguages.size()); i++)
			(allLanguages[i].isFavorite ? favoriteIndices : regularIndices).push_back(i);
		std::sort(favoriteIndices.begin(), favoriteIndices.end(), [](int a, int b) {
			if (allLanguages[a].favoriteTime != allLanguages[b].favoriteTime)
				return allLanguages[a].favoriteTime > allLanguages[b].favoriteTime;
			return allLanguages[a].displayName < allLanguages[b].displayName;
		});
		std::sort(regularIndices.begin(), regularIndices.end(), [](int a, int b) { return allLanguages[a].displayName < allLanguages[b].displayName; });
		displayOrder.insert(displayOrder.end(), favoriteIndices.begin(), favoriteIndices.end());
		displayOrder.insert(displayOrder.end(), regularIndices.begin(), regularIndices.end());
	}

	void PruneExcessFavorites()
	{
		int currentFavorites = CountFavorites();
		while (currentFavorites > g_maxFavorites)
		{
			const int oldestIndex = FindOldestFavorite();
			if (oldestIndex == -1)
				break;
			allLanguages[oldestIndex].isFavorite = false;
			allLanguages[oldestIndex].favoriteTime = 0;
			currentFavorites--;
		}
		UpdateDisplayOrder();
	}

	void LoadConfiguration()
	{
		if (allLanguages.empty())
			InitializeLanguages();
		QFile file(QString::fromStdString(GetConfigFilePath()));
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
			return;
		std::vector<int> favoriteIDs;
		QTextStream in(&file);
		while (!in.atEnd())
		{
			const QString line = in.readLine();
			const int eq = line.indexOf('=');
			if (eq < 0)
				continue;
			const QString key = line.left(eq), value = line.mid(eq + 1).trimmed();
			if (key == QLatin1String("MaxFavorites"))
				g_maxFavorites = std::clamp(value.toInt(), 1, 10);
			else if (key == QLatin1String("AutoShowOnNewTab"))
				g_autoShowOnNewTab = value == QLatin1String("1") || value == QLatin1String("true");
			else if (key == QLatin1String("FavoriteIDs"))
				for (const QString& id : value.split(',', Qt::SkipEmptyParts))
					favoriteIDs.push_back(id.toInt());
		}
		if (!favoriteIDs.empty())
		{
			for (auto& lang : allLanguages)
			{
				lang.isFavorite = false;
				lang.favoriteTime = 0;
			}
			time_t currentTime = time(nullptr);
			for (int id : favoriteIDs)
				for (auto& lang : allLanguages)
					if (lang.id == id)
					{
						lang.isFavorite = true;
						lang.favoriteTime = currentTime--;
						break;
					}
		}
		UpdateDisplayOrder();
	}

	void SaveConfiguration()
	{
		QFile file(QString::fromStdString(GetConfigFilePath()));
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
			return;
		QTextStream out(&file);
		out << "MaxFavorites=" << g_maxFavorites << "\n";
		out << "AutoShowOnNewTab=" << (g_autoShowOnNewTab ? "1" : "0") << "\n";
		out << "FavoriteIDs=";
		bool first = true;
		for (int idx : displayOrder) // NPLX: newest first, so the order survives a restart
		{
			if (!allLanguages[idx].isFavorite)
				continue;
			if (!first)
				out << ",";
			out << allLanguages[idx].id;
			first = false;
		}
		out << "\n";
	}

	void ApplyLanguageToCurrentDoc(int langId)
	{
		const nplx::Host& h = nplx::host();
		h.npp(NPPM_SETCURRENTLANGTYPE, static_cast<WPARAM>(h.npp(NPPM_GETCURRENTBUFFERID)), langId);
	}

	Language* languageById(int id)
	{
		for (auto& l : allLanguages)
			if (l.id == id)
				return &l;
		return nullptr;
	}

	// ---- the dialog: upstream's combo box (headers, favourites in bold), the favourite check box, OK / Cancel
	class LanguageDialog : public QDialog
	{
	public:
		explicit LanguageDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("LanguageSelectorDialog"));
			setWindowTitle(QStringLiteral("Select Language"));
			setAttribute(Qt::WA_DeleteOnClose);
			auto* layout = new QVBoxLayout(this);
			layout->addWidget(new QLabel(QStringLiteral("Select the programming language for this tab:"), this));
			auto* row = new QHBoxLayout;
			_combo = new QComboBox(this);
			_combo->setMaxVisibleItems(10);
			_combo->setMinimumWidth(220);
			QFont f = _combo->font();
			f.setPointSizeF(f.pointSizeF() * 1.2);
			_combo->setFont(f);
			_favorite = new QCheckBox(QStringLiteral("Favourite"), this);
			row->addWidget(_combo, 1);
			row->addWidget(_favorite);
			layout->addLayout(row);
			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &LanguageDialog::apply);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
			connect(_combo, &QComboBox::currentIndexChanged, this, [this] { syncFavorite(); });
			connect(_favorite, &QCheckBox::clicked, this, &LanguageDialog::toggleFavorite);
			UpdateDisplayOrder();
			repopulate(-1);
			_combo->setCurrentIndex(firstSelectable());
			syncFavorite();
		}

		QComboBox* combo() const { return _combo; }

	private:
		int currentId() const { return _combo->currentIndex() < 0 ? HEADER_ALL : _combo->currentData().toInt(); }

		int firstSelectable() const
		{
			for (int i = 0; i < _combo->count(); ++i)
				if (_combo->itemData(i).toInt() > HEADER_FAVORITES)
					return i;
			return -1;
		}

		void addHeader(const char* text, int data)
		{
			_combo->addItem(QString::fromUtf8(text), data);
			auto* model = static_cast<QStandardItemModel*>(_combo->model());
			QStandardItem* item = model->item(_combo->count() - 1);
			item->setFlags(item->flags() & ~(Qt::ItemIsSelectable | Qt::ItemIsEnabled)); // not choosable
			QFont f = _combo->font();
			f.setItalic(true);
			f.setPointSizeF(f.pointSizeF() * 0.8);
			item->setFont(f);
			item->setForeground(QColor(100, 100, 100));
			item->setBackground(QColor(240, 240, 240));
		}

		void repopulate(int selectId)
		{
			const QSignalBlocker block(_combo);
			_combo->clear();
			auto add = [this](const Language& lang) {
				_combo->addItem(QString::fromStdString(lang.displayName), lang.id);
				if (lang.isFavorite)
				{
					QFont f = _combo->font();
					f.setWeight(QFont::DemiBold);
					static_cast<QStandardItemModel*>(_combo->model())->item(_combo->count() - 1)->setFont(f);
				}
			};
			if (CountFavorites() > 0)
			{
				addHeader("Favourites", HEADER_FAVORITES);
				for (int idx : displayOrder)
					if (allLanguages[idx].isFavorite)
						add(allLanguages[idx]);
			}
			addHeader("All languages", HEADER_ALL);
			for (int idx : displayOrder)
				if (!allLanguages[idx].isFavorite)
					add(allLanguages[idx]);
			if (selectId > HEADER_FAVORITES)
				_combo->setCurrentIndex(_combo->findData(selectId));
		}

		void syncFavorite()
		{
			const Language* lang = languageById(currentId());
			_favorite->setEnabled(lang != nullptr);
			_favorite->setChecked(lang && lang->isFavorite);
		}

		void toggleFavorite()
		{
			Language* lang = languageById(currentId());
			if (!lang)
				return;
			if (!lang->isFavorite)
			{
				if (CountFavorites() >= g_maxFavorites)
				{
					const int oldestIndex = FindOldestFavorite();
					if (oldestIndex != -1)
					{
						allLanguages[oldestIndex].isFavorite = false;
						allLanguages[oldestIndex].favoriteTime = 0;
					}
				}
				lang->isFavorite = true;
				lang->favoriteTime = time(nullptr);
				// NPLX: two pinned in the same second keep the newest first
				for (const auto& l : allLanguages)
					if (&l != lang && l.isFavorite && l.favoriteTime >= lang->favoriteTime)
						lang->favoriteTime = l.favoriteTime + 1;
			}
			else
			{
				lang->isFavorite = false;
				lang->favoriteTime = 0;
			}
			const int id = lang->id;
			UpdateDisplayOrder();
			repopulate(id);
			syncFavorite();
		}

		void apply()
		{
			const int id = currentId();
			if (id > HEADER_FAVORITES)
				ApplyLanguageToCurrentDoc(id);
			SaveConfiguration();
			accept();
		}

		QComboBox* _combo;
		QCheckBox* _favorite;
	};

	void ShowLanguageDialog()
	{
		if (allLanguages.empty())
			InitializeLanguages();
		if (g_dialog)
		{
			g_dialog->raise();
			g_dialog->activateWindow();
			return;
		}
		// NPLX: window-modal but not blocking (upstream runs its own message loop), so a new tab opened by a
		// plugin or a script does not wait on the dialog
		g_dialog = new LanguageDialog(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		g_dialog->open();
	}

	void ShowSettingsDialog()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("LanguageSelectorSettings"));
		dlg.setWindowTitle(QStringLiteral("Language Selector Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* row = new QHBoxLayout;
		row->addWidget(new QLabel(QStringLiteral("Maximum favourite items:"), &dlg));
		auto* limit = new QSpinBox(&dlg);
		limit->setRange(1, 10);
		limit->setValue(g_maxFavorites);
		row->addWidget(limit);
		row->addStretch();
		layout->addLayout(row);
		auto* autoShow = new QCheckBox(QStringLiteral("Show the language selection dialogue on new tabs"), &dlg);
		autoShow->setChecked(g_autoShowOnNewTab);
		layout->addWidget(autoShow);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		const int oldLimit = g_maxFavorites;
		g_maxFavorites = limit->value();
		g_autoShowOnNewTab = autoShow->isChecked();
		if (g_maxFavorites < oldLimit && !allLanguages.empty())
			PruneExcessFavorites();
		SaveConfiguration();
	}

	void About()
	{
		nplx::showAbout(NPLX_PORT_INFO, "This plug-in allows you to quickly select the programming language for the current tab, and by consequence the corresponding syntax highlighting.\nFeatures:\n- Auto-show the selection dialogue on new tabs from a drop-down list containing all the supported languages.\n- Pin your favourite languages on top of the list for quick access.\n- Configurable favourite list size (when favourites are full, the oldest one is removed).\nCopyright Abdellah Hassaine, May 2026", static_cast<QWidget*>(nplx::host().data()._nppHandle));
	}

	bool currentIsNewTab()
	{
		char ext[1024] = {};
		nplx::host().npp(NPPM_GETEXTPART_UTF8, sizeof(ext), reinterpret_cast<LPARAM>(ext));
		return ext[0] == '\0';
	}

	bool alreadyShown(UINT_PTR id) { return std::find(g_shownBuffers.begin(), g_shownBuffers.end(), id) != g_shownBuffers.end(); }

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Select Language");
			funcItem[0]._pFunc = ShowLanguageDialog;
			nplx::setItemName(funcItem[1], "Settings");
			funcItem[1]._pFunc = ShowSettingsDialog;
			nplx::setItemName(funcItem[2], "About");
			funcItem[2]._pFunc = About;
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
			{
				LoadConfiguration();
				g_nppReady = true;
				g_isShuttingDown = false;
				g_shownBuffers.clear();
				const UINT_PTR currentBufferId = static_cast<UINT_PTR>(h.npp(NPPM_GETCURRENTBUFFERID));
				g_shownBuffers.push_back(currentBufferId);
				// a small delay so NotePadLX is fully drawn before the dialog shows (upstream: a 300 ms timer)
				if (g_autoShowOnNewTab && currentIsNewTab())
					QTimer::singleShot(300, qApp, ShowLanguageDialog);
				return;
			}
			case NPPN_BEFORESHUTDOWN:
				g_isShuttingDown = true;
				g_nppReady = false;
				return;
			case NPPN_FILEBEFORECLOSE:
				g_shownBuffers.erase(std::remove(g_shownBuffers.begin(), g_shownBuffers.end(), n->nmhdr.idFrom), g_shownBuffers.end());
				return;
			case NPPN_BUFFERACTIVATED:
			{
				if (g_isShuttingDown || !g_nppReady || !g_autoShowOnNewTab)
					return;
				const UINT_PTR bufferId = static_cast<UINT_PTR>(h.npp(NPPM_GETCURRENTBUFFERID));
				if (alreadyShown(bufferId))
					return;
				g_shownBuffers.push_back(bufferId);
				if (currentIsNewTab())
					ShowLanguageDialog();
				return;
			}
			default:
				return;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return 0; }
}

NPLX_PLUGIN_ENTRY_POINTS("Language Selector", funcItem, nbFunc, notify, message)

// for the tests: the dialog shown, if any
NPLX_PLUGIN_EXPORT QDialog* nplxLanguageSelectorDialog() { return g_dialog; }
