// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// The dialogs of upstream/ui in Qt, with the same controls and settings: Settings (Simple and Advanced tabs),
// Choose Languages, Remove Dictionaries, Download Dictionaries, Connection Settings and Aspell Options.
// NPLX:
//   - Download: the GitHub repositories (the LibreOffice dictionaries by default, as upstream) and local folders,
//     through QNetworkAccessManager and the proxy of Connection Settings; FTP addresses (upstream's second default)
//     aren't supported (Qt has no FTP client), the dialog says so.
//   - The Aspell library is libaspell.so.15 (GNU Aspell of the distribution) by default; the "Aspell for Win32"
//     link is replaced by the packages to install.
//   - "Install for All Users" writes to the system path (/usr/share/hunspell by default), which needs the rights.
//   - The progress of a download is a QProgressDialog (upstream: its own dialog).
#include "Glue.h"

#include "NplxPluginKit.h"
#include "NplxTheme.h"
#include "common/IniWorker.h"
#include "common/enum_range.h"
#include "common/winapi.h"
#include "network/UrlHelpers.h"
#include "npp/NppInterface.h"
#include "plugin/Constants.h"
#include "plugin/Plugin.h"
#include "plugin/Settings.h"
#include "spellers/AspellInterface.h"
#include "spellers/HunspellInterface.h"
#include "spellers/LanguageInfo.h"
#include "spellers/SpellerContainer.h"
#include "spellers/SpellerInterface.h"

#include "json.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <ctime>
#include <iomanip>
#include <sstream>

namespace {
QString qs(const std::wstring& s) { return QString::fromStdWString(s); }
QString rs(UINT id) { return qs(rc_str(id)); }
std::wstring ws(const QString& s) { return s.toStdWString(); }

QList<QPointer<QDialog>> g_open_dialogs;

void track(QDialog* dlg)
{
	g_open_dialogs.removeAll(nullptr);
	g_open_dialogs.append(dlg);
}

const std::vector<std::wstring>& indic_names()
{
	static const std::vector<std::wstring> names = {rc_str(IDS_PLAIN), rc_str(IDS_SQUIGGLE), rc_str(IDS_TT), rc_str(IDS_DIAGONAL),
		rc_str(IDS_STRIKE), rc_str(IDS_HIDDEN), rc_str(IDS_BOX), rc_str(IDS_ROUND_BOX), rc_str(IDS_STRAIGHT_BOX), rc_str(IDS_DASH),
		rc_str(IDS_DOTS), rc_str(IDS_SQUIGGLE_LOW)};
	return names;
}

QColor from_bgr(int c) { return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); }
int to_bgr(const QColor& c) { return c.red() | (c.green() << 8) | (c.blue() << 16); }

void set_color_button(QPushButton* b, const QColor& c)
{
	b->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: 1px solid palette(mid); min-width: 28px; }").arg(c.name()));
}

// ------------------------------------------------------------------------------------------------------------------
// Settings

class SettingsDialog : public QDialog
{
public:
	SettingsDialog(const Settings& settings, const SpellerContainer& speller_container, QWidget* parent)
		: QDialog(parent), m_settings(settings), m_speller_container(speller_container)
	{
		setObjectName(QStringLiteral("DSpellCheckSettings"));
		setWindowTitle(QStringLiteral("DSpellCheck Settings"));
		auto* lay = new QVBoxLayout(this);
		auto* tabs = new QTabWidget(this);
		tabs->setObjectName(QStringLiteral("tabs"));
		tabs->addTab(build_simple(), rs(IDS_SIMPLE_TAB_TEXT));
		tabs->addTab(build_advanced(), rs(IDS_ADVANCED_TAB_TEXT));
		lay->addWidget(tabs);
		auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
		box->setObjectName(QStringLiteral("buttons"));
		lay->addWidget(box);
		connect(box, &QDialogButtonBox::accepted, this, [this]() {
			apply();
			accept();
		});
		connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(box->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this]() { apply(); });
		m_connection = m_speller_container.speller_status_changed.connect([this]() { update_language_controls(); });
		update_controls();
	}

	~SettingsDialog() override
	{
		if (m_connection)
			m_speller_container.speller_status_changed.disconnect(*m_connection);
	}

private:
	QWidget* build_simple()
	{
		auto* w = new QWidget(this);
		w->setObjectName(QStringLiteral("simple"));
		auto* lay = new QVBoxLayout(w);

		auto* lib_row = new QHBoxLayout();
		lib_row->addWidget(new QLabel(QStringLiteral("Library:"), w));
		m_library = new QComboBox(w);
		m_library->setObjectName(QStringLiteral("library"));
		for (auto id : {SpellerId::hunspell, SpellerId::aspell})
			m_library->addItem(qs(gui_string(id)), static_cast<int>(id));
		lib_row->addWidget(m_library, 1);
		lay->addLayout(lib_row);

		m_lib_group = new QGroupBox(w);
		auto* g = new QVBoxLayout(m_lib_group);
		m_hunspell_path_type = new QComboBox(m_lib_group);
		m_hunspell_path_type->setObjectName(QStringLiteral("hunspellPathType"));
		m_hunspell_path_type->addItems({rs(IDS_FOR_CURRENT_USER), rs(IDS_FOR_ALL_USERS)});
		m_aspell_link = new QLabel(QStringLiteral("GNU Aspell: install the aspell package and a dictionary (aspell-en, aspell-de...)"), m_lib_group);
		m_aspell_link->setWordWrap(true);
		g->addWidget(m_aspell_link);
		auto* path_row = new QHBoxLayout();
		m_lib_path = new QLineEdit(m_lib_group);
		m_lib_path->setObjectName(QStringLiteral("libPath"));
		m_system_path = new QLineEdit(m_lib_group);
		m_system_path->setObjectName(QStringLiteral("systemPath"));
		auto* browse = new QPushButton(QStringLiteral("..."), m_lib_group);
		browse->setObjectName(QStringLiteral("browse"));
		path_row->addWidget(m_lib_path, 1);
		path_row->addWidget(m_system_path, 1);
		path_row->addWidget(browse);
		g->addLayout(path_row);
		auto* row2 = new QHBoxLayout();
		m_configure_aspell = new QPushButton(QStringLiteral("Configure Aspell..."), m_lib_group);
		m_configure_aspell->setObjectName(QStringLiteral("configureAspell"));
		row2->addWidget(m_configure_aspell);
		row2->addWidget(m_hunspell_path_type);
		auto* reset_path = new QPushButton(QStringLiteral("Reset to Default"), m_lib_group);
		reset_path->setObjectName(QStringLiteral("resetPath"));
		row2->addWidget(reset_path);
		g->addLayout(row2);
		auto* row3 = new QHBoxLayout();
		m_aspell_status = new QLabel(m_lib_group);
		m_aspell_status->setObjectName(QStringLiteral("aspellStatus"));
		m_one_user_dic = new QCheckBox(QStringLiteral("Unified User Dictionary"), m_lib_group);
		m_one_user_dic->setObjectName(QStringLiteral("unifiedUserDictionary"));
		row3->addWidget(m_aspell_status, 1);
		row3->addWidget(m_one_user_dic, 1);
		auto* dl_col = new QVBoxLayout();
		m_download = new QPushButton(QStringLiteral("Download..."), m_lib_group);
		m_download->setObjectName(QStringLiteral("download"));
		m_remove = new QPushButton(QStringLiteral("Remove Dictionaries..."), m_lib_group);
		m_remove->setObjectName(QStringLiteral("removeDictionaries"));
		dl_col->addWidget(m_download);
		dl_col->addWidget(m_remove);
		row3->addLayout(dl_col);
		g->addLayout(row3);
		lay->addWidget(m_lib_group);

		auto* form = new QFormLayout();
		m_language_name_style = new QComboBox(w);
		m_language_name_style->setObjectName(QStringLiteral("languageNameStyle"));
		for (auto style : enum_range<LanguageNameStyle>())
			m_language_name_style->addItem(qs(gui_string(style)), static_cast<int>(style));
		form->addRow(QStringLiteral("Language Naming Style:"), m_language_name_style);
		m_language = new QComboBox(w);
		m_language->setObjectName(QStringLiteral("language"));
		form->addRow(QStringLiteral("Language:"), m_language);
		m_suggestions_num = new QSpinBox(w);
		m_suggestions_num->setObjectName(QStringLiteral("suggestionsNumber"));
		m_suggestions_num->setRange(1, 20);
		form->addRow(QStringLiteral("Max Number of Suggestions:"), m_suggestions_num);
		lay->addLayout(form);

		auto* ft = new QGroupBox(QStringLiteral("File Types (Separate with semicolon ( ; ) )"), w);
		auto* ftl = new QVBoxLayout(ft);
		auto* radios = new QHBoxLayout();
		m_check_those = new QRadioButton(QStringLiteral("Check only those:"), ft);
		m_check_those->setObjectName(QStringLiteral("checkOnlyThose"));
		m_check_not_those = new QRadioButton(QStringLiteral("Check only NOT those:"), ft);
		m_check_not_those->setObjectName(QStringLiteral("checkOnlyNotThose"));
		radios->addWidget(m_check_those);
		radios->addWidget(m_check_not_those);
		ftl->addLayout(radios);
		m_file_types = new QLineEdit(ft);
		m_file_types->setObjectName(QStringLiteral("fileTypes"));
		ftl->addWidget(m_file_types);
		lay->addWidget(ft);

		auto* code = new QGroupBox(QStringLiteral("In code, check only:"), w);
		auto* cl = new QHBoxLayout(code);
		m_check_comments = new QCheckBox(QStringLiteral("Comments"), code);
		m_check_comments->setObjectName(QStringLiteral("checkComments"));
		m_check_strings = new QCheckBox(QStringLiteral("Strings"), code);
		m_check_strings->setObjectName(QStringLiteral("checkStrings"));
		m_check_varfunc = new QCheckBox(QStringLiteral("Function/Variable names"), code);
		m_check_varfunc->setObjectName(QStringLiteral("checkFunctionNames"));
		cl->addWidget(m_check_comments);
		cl->addWidget(m_check_strings);
		cl->addWidget(m_check_varfunc);
		lay->addWidget(code);

		auto* sugg = new QFormLayout();
		m_sugg_type = new QComboBox(w);
		m_sugg_type->setObjectName(QStringLiteral("suggestionsControl"));
		for (auto mode : enum_range<SuggestionMode>())
			m_sugg_type->addItem(qs(gui_string(mode)), static_cast<int>(mode));
		sugg->addRow(QStringLiteral("Suggestions Control:"), m_sugg_type);
		lay->addLayout(sugg);
		m_select_on_menu = new QCheckBox(QStringLiteral("Select the Misspelled Words when Menu is Triggered"), w);
		m_select_on_menu->setObjectName(QStringLiteral("selectMisspelledOnMenu"));
		lay->addWidget(m_select_on_menu);
		lay->addStretch(1);

		connect(m_library, &QComboBox::activated, this, [this]() {
			auto mut = m_settings.modify();
			mut->data.active_speller_lib_id = static_cast<SpellerId>(m_library->currentData().toInt());
			// keep the choices of the other controls (upstream's apply_lib_change applies them first)
			apply_to(*mut, false);
		});
		connect(m_hunspell_path_type, &QComboBox::currentIndexChanged, this, [this]() { fill_lib_info(); });
		connect(browse, &QPushButton::clicked, this, [this]() { browse_path(); });
		connect(reset_path, &QPushButton::clicked, this, [this]() { reset_speller_path(); });
		connect(m_configure_aspell, &QPushButton::clicked, this, [this]() { nplx_dsc_aspell_options_dialog(m_settings, m_speller_container, this); });
		connect(m_download, &QPushButton::clicked, this, [this]() { nplx_dsc_download_dictionaries_dialog(m_settings, m_speller_container); });
		connect(m_remove, &QPushButton::clicked, this, [this]() { nplx_dsc_remove_dictionaries_dialog(m_settings, m_speller_container); });
		connect(m_language_name_style, &QComboBox::activated, this, [this]() {
			auto mut = m_settings.modify();
			mut->data.language_name_style = static_cast<LanguageNameStyle>(m_language_name_style->currentData().toInt());
		});
		return w;
	}

	QWidget* build_advanced()
	{
		auto* w = new QWidget(this);
		w->setObjectName(QStringLiteral("advanced"));
		auto* lay = new QVBoxLayout(w);
		m_tokenization = new QComboBox(w);
		m_tokenization->setObjectName(QStringLiteral("tokenizationStyle"));
		for (auto style : enum_range<TokenizationStyle>())
			m_tokenization->addItem(qs(gui_string(style)), static_cast<int>(style));
		lay->addWidget(m_tokenization);
		auto* delim_row = new QHBoxLayout();
		m_delimiter_exclusions = new QLineEdit(w);
		m_delimiter_exclusions->setObjectName(QStringLiteral("delimiterExclusions"));
		m_delimiters = new QLineEdit(w);
		m_delimiters->setObjectName(QStringLiteral("delimiters"));
		m_delimiters->setToolTip(rs(IDS_DELIMITER_TOOLTIP));
		auto* reset_delims = new QPushButton(QStringLiteral("Reset"), w);
		reset_delims->setObjectName(QStringLiteral("resetDelimiters"));
		delim_row->addWidget(m_delimiter_exclusions, 1);
		delim_row->addWidget(m_delimiters, 1);
		delim_row->addWidget(reset_delims);
		lay->addLayout(delim_row);
		m_split_camel_case = new QCheckBox(QStringLiteral("Split CamelCase Words"), w);
		m_split_camel_case->setObjectName(QStringLiteral("splitCamelCase"));
		lay->addWidget(m_split_camel_case);
		m_remove_boundary_apostrophes = new QCheckBox(QStringLiteral("Treat starting/ending apostrophe as delimiter"), w);
		m_remove_boundary_apostrophes->setObjectName(QStringLiteral("removeBoundaryApostrophes"));
		m_remove_boundary_apostrophes->setToolTip(rs(IDS_REMOVE_ENDING_APOSTROPHE_TOOLTIP));
		lay->addWidget(m_remove_boundary_apostrophes);
		auto* delay_row = new QHBoxLayout();
		delay_row->addWidget(new QLabel(QStringLiteral("Typing Recheck Delay (ms):"), w));
		m_recheck_delay = new QSpinBox(w);
		m_recheck_delay->setObjectName(QStringLiteral("recheckDelay"));
		m_recheck_delay->setRange(0, 30000);
		m_recheck_delay->setToolTip(rs(IDS_RECHECK_DELAY_TOOLTIP));
		delay_row->addWidget(m_recheck_delay);
		lay->addLayout(delay_row);
		m_check_default_udl = new QCheckBox(QStringLiteral("Check default UDL style"), w);
		m_check_default_udl->setObjectName(QStringLiteral("checkDefaultUdlStyle"));
		lay->addWidget(m_check_default_udl);

		auto* ignore = new QGroupBox(QStringLiteral("Ignore Words"), w);
		auto* il = new QGridLayout(ignore);
		auto cb = [ignore](const char* text, const char* name) {
			auto* c = new QCheckBox(QString::fromUtf8(text), ignore);
			c->setObjectName(QString::fromUtf8(name));
			return c;
		};
		m_ignore_numbers = cb("Containing Numbers", "ignoreNumbers");
		m_ignore_c_start = cb("Starting with Capital Letter", "ignoreStartCapital");
		m_ignore_c_start->setToolTip(rs(IDS_FIRST_CAPITAL_IGNORE_TOOLTIP));
		m_ignore_c_have = cb("Having not First Capital Letter", "ignoreHaveCapital");
		m_ignore_c_all = cb("All Letters Capital", "ignoreAllCapital");
		m_ignore_underscore = cb("Having _", "ignoreUnderscore");
		m_ignore_se_apostrophe = cb("That Start or End with '", "ignoreStartEndApostrophe");
		m_ignore_se_apostrophe->setToolTip(rs(IDS_IGNORE_BOUND_APOSTROPHE_TOOLTIP));
		m_ignore_one_letter = cb("One Letter", "ignoreOneLetter");
		il->addWidget(m_ignore_numbers, 0, 0);
		il->addWidget(m_ignore_c_start, 0, 1);
		il->addWidget(m_ignore_c_have, 1, 0);
		il->addWidget(m_ignore_c_all, 1, 1);
		il->addWidget(m_ignore_underscore, 2, 0);
		il->addWidget(m_ignore_se_apostrophe, 2, 1);
		il->addWidget(m_ignore_one_letter, 3, 0);
		auto* re_row = new QHBoxLayout();
		re_row->addWidget(new QLabel(QStringLiteral("RegExp:"), ignore));
		m_ignore_regexp = new QLineEdit(ignore);
		m_ignore_regexp->setObjectName(QStringLiteral("ignoreRegexp"));
		re_row->addWidget(m_ignore_regexp, 1);
		il->addLayout(re_row, 4, 0, 1, 2);
		lay->addWidget(ignore);

		auto* bottom = new QHBoxLayout();
		auto* left = new QVBoxLayout();
		auto* underline = new QGroupBox(QStringLiteral("Underline Style"), w);
		auto* ul = new QHBoxLayout(underline);
		m_underline_color = new QPushButton(underline);
		m_underline_color->setObjectName(QStringLiteral("underlineColor"));
		m_underline_style = new QComboBox(underline);
		m_underline_style->setObjectName(QStringLiteral("underlineStyle"));
		for (const auto& n : indic_names())
			m_underline_style->addItem(qs(n));
		ul->addWidget(m_underline_color);
		ul->addWidget(m_underline_style, 1);
		left->addWidget(underline);
		auto* conv = new QGroupBox(QStringLiteral("Conversion Settings"), w);
		auto* cvl = new QVBoxLayout(conv);
		m_ignore_yo = new QCheckBox(rs(IDS_CYRILLIC_YO_AS_YE), conv);
		m_ignore_yo->setObjectName(QStringLiteral("convertYo"));
		m_convert_single_quotes = new QCheckBox(QStringLiteral("Convert \u2019 to '"), conv);
		m_convert_single_quotes->setObjectName(QStringLiteral("convertSingleQuotes"));
		cvl->addWidget(m_ignore_yo);
		cvl->addWidget(m_convert_single_quotes);
		left->addWidget(conv);
		bottom->addLayout(left, 1);
		auto* button = new QGroupBox(QStringLiteral("Suggestion Button"), w);
		auto* bl = new QVBoxLayout(button);
		bl->addWidget(new QLabel(QStringLiteral("Size:"), button));
		m_button_size = new QSlider(Qt::Horizontal, button);
		m_button_size->setObjectName(QStringLiteral("buttonSize"));
		m_button_size->setRange(5, 22);
		bl->addWidget(m_button_size);
		bl->addWidget(new QLabel(QStringLiteral("Opacity:"), button));
		m_button_opacity = new QSlider(Qt::Horizontal, button);
		m_button_opacity->setObjectName(QStringLiteral("buttonOpacity"));
		m_button_opacity->setRange(5, 100);
		bl->addWidget(m_button_opacity);
		bottom->addWidget(button);
		lay->addLayout(bottom);
		auto* reset_row = new QHBoxLayout();
		reset_row->addStretch(1);
		auto* reset = new QPushButton(QStringLiteral("Reset to Default..."), w);
		reset->setObjectName(QStringLiteral("resetSettings"));
		reset_row->addWidget(reset);
		lay->addLayout(reset_row);
		lay->addStretch(1);

		connect(m_tokenization, &QComboBox::currentIndexChanged, this, [this]() { update_delimiter_visibility(); });
		connect(reset_delims, &QPushButton::clicked, this, [this]() {
			if (static_cast<TokenizationStyle>(m_tokenization->currentData().toInt()) == TokenizationStyle::by_delimiters)
				m_delimiters->setText(qs(default_delimiters()));
			else
				m_delimiter_exclusions->setText(qs(default_delimiter_exclusions()));
		});
		connect(m_underline_color, &QPushButton::clicked, this, [this]() {
			const QColor c = QColorDialog::getColor(m_color, this, QStringLiteral("Underline Color"));
			if (c.isValid())
			{
				m_color = c;
				set_color_button(m_underline_color, c);
			}
		});
		connect(reset, &QPushButton::clicked, this, [this]() {
			if (MessageBox(this, rc_str(IDS_RESET_SETTINGS_TEXT).c_str(), rc_str(IDS_RESET_SETTINGS_CAPTION).c_str(), MB_YESNO) == IDNO)
				return;
			{
				auto mut = m_settings.modify();
				IniWorker worker{L"", L"", IniWorker::Action::load};
				mut->process(worker);
			}
			update_controls();
		});
		return w;
	}

	void update_delimiter_visibility()
	{
		const auto style = static_cast<TokenizationStyle>(m_tokenization->currentData().toInt());
		m_delimiters->setVisible(style == TokenizationStyle::by_delimiters);
		m_delimiter_exclusions->setVisible(style != TokenizationStyle::by_delimiters);
	}

	void browse_path()
	{
		const bool aspell = m_settings.data.active_speller_lib_id == SpellerId::aspell;
		QLineEdit* target = (!aspell && m_hunspell_path_type->currentIndex() == 1) ? m_system_path : m_lib_path;
		QString chosen;
		if (aspell)
			chosen = QFileDialog::getOpenFileName(this, rs(IDS_ASPELL_LIBRARY), target->text(), QStringLiteral("Shared libraries (*.so*);;All files (*)"));
		else
			chosen = QFileDialog::getExistingDirectory(this, rs(IDS_PICK_A_DIRECTORY), target->text());
		if (!chosen.isEmpty())
			target->setText(chosen);
	}

	void reset_speller_path()
	{
		if (m_settings.data.active_speller_lib_id == SpellerId::aspell)
			m_lib_path->setText(qs(get_default_aspell_path()));
		else if (m_hunspell_path_type->currentIndex() == 0)
			m_lib_path->setText(qs(get_default_hunspell_path()));
		else
			m_system_path->setText(QStringLiteral("/usr/share/hunspell"));
	}

	void fill_lib_info()
	{
		const auto id = m_settings.data.active_speller_lib_id;
		const bool aspell = id == SpellerId::aspell, hunspell = id == SpellerId::hunspell;
		m_aspell_link->setVisible(aspell);
		m_aspell_status->setVisible(aspell);
		m_download->setVisible(hunspell);
		m_remove->setVisible(hunspell);
		m_one_user_dic->setVisible(hunspell);
		m_hunspell_path_type->setVisible(hunspell);
		m_configure_aspell->setVisible(aspell);
		if (aspell)
		{
			m_lib_group->setTitle(rs(IDS_ASPELL_LOCATION));
			m_lib_path->setVisible(true);
			m_system_path->setVisible(false);
			const auto status = m_speller_container.get_aspell_status();
			UINT text = IDS_ASPELL_STATUS_FAIL;
			bool ok = false;
			switch (status)
			{
			case AspellStatus::working: text = IDS_ASPELL_STATUS_OK; ok = true; break;
			case AspellStatus::no_dictionaries: text = IDS_ASPELL_STATUS_NO_DICTS; break;
			case AspellStatus::not_working: text = IDS_ASPELL_STATUS_FAIL; break;
			case AspellStatus::incorrect_bitness: text = IDS_ASPELL_INCORRECT_BITNESS; break;
			}
			m_aspell_status->setText(rs(text));
			m_aspell_status->setStyleSheet(nplx::textColorSheet(ok ? nplx::successColor() : nplx::errorColor()));
			m_configure_aspell->setEnabled(status == AspellStatus::working || status == AspellStatus::no_dictionaries);
			m_lib_path->setText(qs(get_actual_aspell_path(m_settings.data.aspell_dll_path)));
		}
		else
		{
			m_lib_group->setTitle(rs(IDS_HUNSPELL_SETTINGS));
			const bool user = m_hunspell_path_type->currentIndex() == 0;
			m_lib_path->setVisible(user);
			m_system_path->setVisible(!user);
			m_lib_path->setText(qs(m_settings.data.hunspell_user_path));
		}
		m_system_path->setText(qs(m_settings.data.hunspell_system_path));
	}

	void update_language_controls()
	{
		m_language->clear();
		const auto langs = m_speller_container.get_available_languages();
		const auto& target = m_settings.get_active_language();
		int selected = 0, i = 0;
		for (const auto& lang : langs)
		{
			if (target == lang.orig_name)
				selected = i;
			m_language->addItem(qs(lang.alias_name), qs(lang.orig_name));
			++i;
		}
		if (target == multiple_language_alias)
			selected = i;
		if (!langs.empty())
			m_language->addItem(rs(IDS_MULTIPLE_LANGUAGES), qs(multiple_language_alias));
		m_language->setCurrentIndex(selected);
		m_language->setEnabled(!langs.empty());
	}

	void update_controls()
	{
		const auto& d = m_settings.data;
		m_library->setCurrentIndex(m_library->findData(static_cast<int>(d.active_speller_lib_id)));
		fill_lib_info();
		update_language_controls();
		m_language_name_style->setCurrentIndex(m_language_name_style->findData(static_cast<int>(d.language_name_style)));
		m_suggestions_num->setValue(d.suggestion_count);
		(d.check_those ? m_check_those : m_check_not_those)->setChecked(true);
		m_file_types->setText(qs(d.file_types));
		m_check_comments->setChecked(d.check_comments);
		m_check_strings->setChecked(d.check_strings);
		m_check_varfunc->setChecked(d.check_variable_functions);
		m_one_user_dic->setChecked(d.use_unified_dictionary);
		m_sugg_type->setCurrentIndex(m_sugg_type->findData(static_cast<int>(d.suggestions_mode)));
		m_select_on_menu->setChecked(d.select_word_on_context_menu_click);

		m_tokenization->setCurrentIndex(m_tokenization->findData(static_cast<int>(d.tokenization_style)));
		m_delimiters->setText(qs(d.delimiters));
		m_delimiter_exclusions->setText(qs(d.delimiter_exclusions));
		update_delimiter_visibility();
		m_split_camel_case->setChecked(d.split_camel_case);
		m_remove_boundary_apostrophes->setChecked(d.remove_boundary_apostrophes);
		m_recheck_delay->setValue(d.recheck_delay);
		m_check_default_udl->setChecked(d.check_default_udl_style);
		m_ignore_numbers->setChecked(d.ignore_containing_digit);
		m_ignore_c_start->setChecked(d.ignore_starting_with_capital);
		m_ignore_c_have->setChecked(d.ignore_having_a_capital);
		m_ignore_c_all->setChecked(d.ignore_all_capital);
		m_ignore_underscore->setChecked(d.ignore_having_underscore);
		m_ignore_se_apostrophe->setChecked(d.ignore_starting_or_ending_with_apostrophe);
		m_ignore_one_letter->setChecked(d.ignore_one_letter);
		m_ignore_regexp->setText(qs(d.ignore_regexp_str));
		m_ignore_regexp->setStyleSheet(m_settings.get_regexp_error() ? QStringLiteral("QLineEdit { color: %1; }").arg(nplx::errorColor().name()) : QString());
		m_ignore_regexp->setToolTip(m_settings.get_regexp_error() ? QString::fromUtf8(m_settings.get_regexp_error()->what()) : QString());
		m_color = from_bgr(d.underline_color);
		set_color_button(m_underline_color, m_color);
		m_underline_style->setCurrentIndex(d.underline_style);
		m_ignore_yo->setChecked(d.ignore_yo);
		m_convert_single_quotes->setChecked(d.convert_single_quotes);
		m_button_size->setValue(d.suggestion_button_size);
		m_button_opacity->setValue(d.suggestion_button_opacity);
	}

	void apply_to(Settings& s, bool with_language)
	{
		auto& d = s.data;
		if (with_language && m_language->isEnabled() && m_language->currentIndex() >= 0)
			s.get_active_language() = ws(m_language->currentData().toString());
		d.suggestion_count = m_suggestions_num->value();
		if (d.active_speller_lib_id == SpellerId::aspell)
			d.aspell_dll_path = ws(m_lib_path->text());
		else if (d.active_speller_lib_id == SpellerId::hunspell)
		{
			d.hunspell_user_path = ws(m_lib_path->text());
			d.hunspell_system_path = ws(m_system_path->text());
		}
		d.check_those = m_check_those->isChecked();
		d.file_types = ws(m_file_types->text());
		d.suggestions_mode = static_cast<SuggestionMode>(m_sugg_type->currentData().toInt());
		d.check_comments = m_check_comments->isChecked();
		d.check_strings = m_check_strings->isChecked();
		d.check_variable_functions = m_check_varfunc->isChecked();
		d.use_unified_dictionary = m_one_user_dic->isChecked();
		d.select_word_on_context_menu_click = m_select_on_menu->isChecked();
		d.language_name_style = static_cast<LanguageNameStyle>(m_language_name_style->currentData().toInt());

		d.delimiters = ws(m_delimiters->text());
		d.ignore_yo = m_ignore_yo->isChecked();
		d.convert_single_quotes = m_convert_single_quotes->isChecked();
		d.remove_boundary_apostrophes = m_remove_boundary_apostrophes->isChecked();
		d.underline_color = to_bgr(m_color);
		d.underline_style = m_underline_style->currentIndex();
		d.recheck_delay = m_recheck_delay->value();
		d.check_default_udl_style = m_check_default_udl->isChecked();
		d.ignore_containing_digit = m_ignore_numbers->isChecked();
		d.ignore_starting_with_capital = m_ignore_c_start->isChecked();
		d.ignore_having_a_capital = m_ignore_c_have->isChecked();
		d.ignore_all_capital = m_ignore_c_all->isChecked();
		d.ignore_having_underscore = m_ignore_underscore->isChecked();
		d.ignore_starting_or_ending_with_apostrophe = m_ignore_se_apostrophe->isChecked();
		d.ignore_one_letter = m_ignore_one_letter->isChecked();
		d.suggestion_button_size = m_button_size->value();
		d.suggestion_button_opacity = m_button_opacity->value();
		d.tokenization_style = static_cast<TokenizationStyle>(m_tokenization->currentData().toInt());
		d.delimiter_exclusions = ws(m_delimiter_exclusions->text());
		d.split_camel_case = m_split_camel_case->isChecked();
		d.ignore_regexp_str = ws(m_ignore_regexp->text());
	}

	void apply()
	{
		{
			auto mut = m_settings.modify();
			apply_to(*mut, true);
		}
		update_controls();
	}

	const Settings& m_settings;
	const SpellerContainer& m_speller_container;
	std::optional<lsignal::connection> m_connection;
	QColor m_color;
	QComboBox *m_library = nullptr, *m_hunspell_path_type = nullptr, *m_language_name_style = nullptr, *m_language = nullptr, *m_sugg_type = nullptr;
	QGroupBox* m_lib_group = nullptr;
	QLabel *m_aspell_link = nullptr, *m_aspell_status = nullptr;
	QLineEdit *m_lib_path = nullptr, *m_system_path = nullptr, *m_file_types = nullptr;
	QPushButton *m_configure_aspell = nullptr, *m_download = nullptr, *m_remove = nullptr, *m_underline_color = nullptr;
	QCheckBox *m_one_user_dic = nullptr, *m_check_comments = nullptr, *m_check_strings = nullptr, *m_check_varfunc = nullptr, *m_select_on_menu = nullptr;
	QSpinBox *m_suggestions_num = nullptr, *m_recheck_delay = nullptr;
	QRadioButton *m_check_those = nullptr, *m_check_not_those = nullptr;
	QComboBox *m_tokenization = nullptr, *m_underline_style = nullptr;
	QLineEdit *m_delimiters = nullptr, *m_delimiter_exclusions = nullptr, *m_ignore_regexp = nullptr;
	QCheckBox *m_split_camel_case = nullptr, *m_remove_boundary_apostrophes = nullptr, *m_check_default_udl = nullptr, *m_ignore_numbers = nullptr,
			  *m_ignore_c_start = nullptr, *m_ignore_c_have = nullptr, *m_ignore_c_all = nullptr, *m_ignore_underscore = nullptr,
			  *m_ignore_se_apostrophe = nullptr, *m_ignore_one_letter = nullptr, *m_ignore_yo = nullptr, *m_convert_single_quotes = nullptr;
	QSlider *m_button_size = nullptr, *m_button_opacity = nullptr;
};

// ------------------------------------------------------------------------------------------------------------------
// a checked list with OK/Cancel (Choose Languages, Remove Dictionaries)

QListWidget* checked_list(QWidget* parent, const char* name)
{
	auto* list = new QListWidget(parent);
	list->setObjectName(QString::fromUtf8(name));
	return list;
}

void add_checked(QListWidget* list, const QString& text, bool checked)
{
	auto* item = new QListWidgetItem(text, list);
	item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
	item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
}

// ------------------------------------------------------------------------------------------------------------------
// Download

struct RemoteDictionary
{
	std::wstring name;  // the file name without .aff
	std::wstring title; // its alias
	bool recognized = false;
	QString aff_url, dic_url; // http(s) URLs or local paths
};

QNetworkProxy proxy_of(const Settings::Data& d)
{
	if (!d.use_proxy || d.proxy_type != ProxyType::web_proxy || d.proxy_host_name.empty())
		return QNetworkProxy(QNetworkProxy::DefaultProxy);
	QNetworkProxy p(QNetworkProxy::HttpProxy, qs(d.proxy_host_name), static_cast<quint16>(d.proxy_port));
	if (!d.proxy_is_anonymous)
	{
		p.setUser(qs(d.proxy_user_name));
		p.setPassword(qs(d.proxy_password));
	}
	return p;
}

class DownloadDialog : public QDialog
{
public:
	DownloadDialog(const Settings& settings, const SpellerContainer& speller_container, QWidget* parent)
		: QDialog(parent), m_settings(settings), m_speller_container(speller_container)
	{
		setObjectName(QStringLiteral("DSpellCheckDownload"));
		setWindowTitle(QStringLiteral("Download Dictionaries Dialog"));
		resize(460, 520);
		auto* lay = new QVBoxLayout(this);
		m_address = new QComboBox(this);
		m_address->setObjectName(QStringLiteral("address"));
		m_address->setEditable(true);
		m_address->setInsertPolicy(QComboBox::NoInsert);
		lay->addWidget(m_address);
		m_status = new QLabel(this);
		m_status->setObjectName(QStringLiteral("status"));
		m_status->setWordWrap(true);
		lay->addWidget(m_status);
		m_list = checked_list(this, "files");
		lay->addWidget(m_list, 1);
		auto* row = new QHBoxLayout();
		m_install_system = new QCheckBox(QStringLiteral("Install for All Users"), this);
		m_install_system->setObjectName(QStringLiteral("installForAllUsers"));
		row->addWidget(m_install_system);
		row->addStretch(1);
		auto* proxy = new QPushButton(QStringLiteral("Connection Settings..."), this);
		proxy->setObjectName(QStringLiteral("connectionSettings"));
		row->addWidget(proxy);
		lay->addLayout(row);
		auto* row2 = new QHBoxLayout();
		m_show_only_known = new QCheckBox(QStringLiteral("Show Only Recognized Ones"), this);
		m_show_only_known->setObjectName(QStringLiteral("showOnlyRecognized"));
		row2->addWidget(m_show_only_known);
		row2->addStretch(1);
		auto* refresh = new QToolButton(this);
		refresh->setObjectName(QStringLiteral("refresh"));
		refresh->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
		refresh->setToolTip(rs(IDS_REFRESH_DICTIONARY_LIST_TOOLTIP));
		row2->addWidget(refresh);
		m_install = new QPushButton(QStringLiteral("Install Selected"), this);
		m_install->setObjectName(QStringLiteral("install"));
		m_install->setDefault(true);
		row2->addWidget(m_install);
		auto* exit = new QPushButton(QStringLiteral("Exit"), this);
		exit->setObjectName(QStringLiteral("exit"));
		row2->addWidget(exit);
		lay->addLayout(row2);

		m_net.setProxy(proxy_of(m_settings.data));
		m_install_system->setChecked(m_settings.data.download_install_dictionaries_for_all_users);
		m_show_only_known->setChecked(m_settings.data.download_show_only_recognized_dictionaries);
		reset_addresses();

		connect(exit, &QPushButton::clicked, this, &QDialog::reject);
		connect(refresh, &QToolButton::clicked, this, [this]() { update_file_list(); });
		connect(m_address, &QComboBox::activated, this, [this]() { update_file_list(); });
		connect(m_address->lineEdit(), &QLineEdit::returnPressed, this, [this]() { update_file_list(); });
		connect(proxy, &QPushButton::clicked, this, [this]() {
			nplx_dsc_connection_settings_dialog(m_settings, this);
			m_net.setProxy(proxy_of(m_settings.data));
		});
		connect(m_install_system, &QCheckBox::toggled, this, [this](bool on) {
			auto mut = m_settings.modify();
			mut->data.download_install_dictionaries_for_all_users = on;
		});
		connect(m_show_only_known, &QCheckBox::toggled, this, [this](bool on) {
			{
				auto mut = m_settings.modify();
				mut->data.download_show_only_recognized_dictionaries = on;
			}
			update_list_box();
		});
		connect(m_install, &QPushButton::clicked, this, [this]() { download_selected(); });
		connect(m_list, &QListWidget::itemChanged, this, [this]() { update_install_button(); });
		QTimer::singleShot(0, this, [this]() { update_file_list(); });
	}

	~DownloadDialog() override
	{
		if (m_reply)
			m_reply->abort();
	}

private:
	static QStringList default_servers() { return {QStringLiteral("https://github.com/LibreOffice/dictionaries")}; }

	void reset_addresses()
	{
		m_address->clear();
		m_address->addItems(default_servers());
		for (const auto& s : m_settings.data.server_names)
			if (!s.empty())
				m_address->addItem(qs(s));
		const int idx = m_settings.data.last_used_address_index;
		const int pos = idx < USER_SERVER_CONST ? idx : idx - USER_SERVER_CONST + static_cast<int>(default_servers().size());
		m_address->setCurrentIndex(std::clamp(pos, 0, m_address->count() - 1));
	}

	// upstream's preserve_current_address_index / add_user_server: the address is remembered
	void remember_address(const QString& address)
	{
		auto mut = m_settings.modify();
		const QStringList defaults = default_servers();
		if (const int d = defaults.indexOf(address); d >= 0)
		{
			mut->data.last_used_address_index = d;
			return;
		}
		auto& names = mut->data.server_names;
		for (int i = 0; i < static_cast<int>(names.size()); ++i)
			if (qs(names[i]) == address)
			{
				mut->data.last_used_address_index = USER_SERVER_CONST + i;
				return;
			}
		for (int i = static_cast<int>(names.size()) - 1; i > 0; --i)
			names[i] = names[i - 1];
		names[0] = ws(address);
		mut->data.last_used_address_index = USER_SERVER_CONST;
	}

	void set_status(const QString& text, bool ok)
	{
		m_status->setText(text);
		m_status->setStyleSheet(nplx::textColorSheet(ok ? nplx::successColor() : nplx::errorColor()));
	}

	QNetworkReply* get(const QString& url)
	{
		QNetworkRequest req{QUrl(url)};
		req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("DSpellCheck"));
		req.setTransferTimeout(15000);
		return m_net.get(req);
	}

	// one GET, waited for with an event loop (the dialog stays live); empty on error, with the status set
	std::optional<QByteArray> fetch(const QString& url, QString* error)
	{
		m_reply = get(url);
		QEventLoop loop;
		connect(m_reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec();
		QNetworkReply* reply = m_reply;
		m_reply = nullptr;
		reply->deleteLater();
		const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (reply->error() != QNetworkReply::NoError && http == 0)
		{
			*error = QString::fromStdWString(wstring_printf(rc_str(IDS_STATUS_NETWORK_ERROR_PS).c_str(), ws(reply->errorString()).c_str()));
			return std::nullopt;
		}
		if (http >= 400)
		{
			*error = QString::fromStdWString(wstring_printf(rc_str(IDS_STATUS_HTTP_ERROR_PD).c_str(), http));
			return std::nullopt;
		}
		return reply->readAll();
	}

	void update_file_list()
	{
		if (m_busy)
			return;
		const QString address = m_address->currentText().trimmed();
		m_list->clear();
		m_current.clear();
		update_install_button();
		if (address.isEmpty())
			return;
		if (UrlHelpers::is_ftp_url(ws(address)))
		{
			set_status(QStringLiteral("Status: FTP addresses aren't supported in NotePadLX, use a GitHub repository or a local folder"), false);
			return;
		}
		remember_address(address);
		m_busy = true;
		set_status(rs(IDS_STATUS_LOADING), true);
		QString error;
		if (UrlHelpers::is_github_url(ws(address)))
			list_github(address, &error);
		else
			list_local(address, &error);
		m_busy = false;
		if (!error.isEmpty())
			set_status(error, false);
		else if (m_current.empty())
			set_status(rs(IDS_STATUS_DIRECTORY_EMPTY), false);
		else
			set_status(rs(IDS_STATUS_LIST_SUCCESS), true);
		update_list_box();
	}

	void add_remote(const std::wstring& name, QString aff, QString dic)
	{
		RemoteDictionary r;
		r.name = name;
		std::tie(r.title, r.recognized) = apply_alias(name, m_settings.data.language_name_style == LanguageNameStyle::original
																	? LanguageNameStyle::english
																	: m_settings.data.language_name_style);
		r.aff_url = std::move(aff);
		r.dic_url = std::move(dic);
		m_current.push_back(std::move(r));
	}

	void list_github(const QString& address, QString* error)
	{
		QString root = address;
		while (root.endsWith(QLatin1Char('/')))
			root.chop(1);
		if (auto rate = fetch(QStringLiteral("https://api.github.com/rate_limit"), error))
		{
			try
			{
				const auto j = nlohmann::json::parse(rate->toStdString());
				const auto core = j["resources"]["core"];
				if (core["remaining"] == 0)
				{
					const auto reset_secs = core["reset"].get<time_t>();
					std::wstringstream wss;
					wss << std::put_time(std::localtime(&reset_secs), L"%H:%M");
					*error = qs(wstring_printf(rc_str(IDS_GITHUB_API_RATE_LIMIT_EXCEEDED_PD_PS).c_str(), core["limit"].get<int>(), wss.str().c_str()));
					return;
				}
			}
			catch (const std::exception&)
			{
			}
		}
		else
			return;
		for (const wchar_t* branch : {L"master", L"main"})
		{
			QString err;
			auto tree = fetch(qs(UrlHelpers::github_url_to_api_recursive_tree_url(ws(root), branch)), &err);
			if (!tree)
			{
				*error = err;
				continue;
			}
			error->clear();
			nlohmann::json nodes;
			try
			{
				nodes = nlohmann::json::parse(tree->toStdString())["tree"];
			}
			catch (const std::exception& e)
			{
				*error = rs(IDS_STATUS_HTML_PARSING_FAIL);
				continue;
			}
			if (!nodes.is_array() || nodes.empty())
				continue;
			const QString download = qs(UrlHelpers::github_file_url_to_download_url(ws(root), branch));
			std::set<std::string> paths;
			for (auto& node : nodes)
				if (node.is_object() && node["type"] == "blob")
					paths.insert(node["path"].get<std::string>());
			for (const auto& path : paths)
			{
				if (path.size() < 4 || path.compare(path.size() - 4, 4, ".aff") != 0)
					continue;
				const std::string base = path.substr(0, path.size() - 4);
				if (!paths.count(base + ".dic"))
					continue;
				const auto slash = base.rfind('/');
				const std::string name = slash == std::string::npos ? base : base.substr(slash + 1);
				add_remote(utf8_to_wstring(name.c_str()), download + QString::fromStdString(path), download + QString::fromStdString(base + ".dic"));
			}
			return;
		}
	}

	void list_local(const QString& address, QString* error)
	{
		QString path = address;
		if (path.startsWith(QStringLiteral("file://")))
			path = QUrl(path).toLocalFile();
		QDir dir(path);
		if (!dir.exists())
		{
			*error = rs(IDS_STATUS_URL_OPEN_FAIL);
			return;
		}
		for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("*.aff")}, QDir::Files, QDir::Name))
		{
			const QString dic = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".dic");
			if (QFileInfo::exists(dic))
				add_remote(ws(fi.completeBaseName()), fi.absoluteFilePath(), dic);
		}
	}

	void update_list_box()
	{
		QSignalBlocker block(m_list);
		m_list->clear();
		m_shown.clear();
		for (int i = 0; i < static_cast<int>(m_current.size()); ++i)
		{
			const auto& r = m_current[i];
			if (m_settings.data.download_show_only_recognized_dictionaries && !r.recognized)
				continue;
			add_checked(m_list, qs(r.title), false);
			m_shown.push_back(i);
		}
		update_install_button();
	}

	void update_install_button()
	{
		bool any = false;
		for (int i = 0; i < m_list->count(); ++i)
			any = any || m_list->item(i)->checkState() == Qt::Checked;
		m_install->setEnabled(any && !m_busy);
	}

	// one file to a local path; false on error (with the message in *error) or cancel
	bool download_to(const QString& source, const QString& target, QProgressDialog& progress, QString* error)
	{
		if (!source.startsWith(QStringLiteral("http")))
		{
			QFile::remove(target);
			if (!QFile::copy(source, target))
			{
				*error = rs(IDS_STATUS_FILE_CANNOT_BE_WRITTEN);
				return false;
			}
			return true;
		}
		m_reply = get(source);
		connect(m_reply, &QNetworkReply::downloadProgress, &progress, [&progress](qint64 got, qint64 total) {
			if (total > 0)
			{
				progress.setMaximum(100);
				progress.setValue(static_cast<int>(got * 100 / total));
				progress.setLabelText(progress.labelText().section(QLatin1Char('\n'), 0, 0) + QLatin1Char('\n')
					+ qs(wstring_printf(rc_str(IDS_PD_OF_PD_BYTES_DOWNLOADED_PD).c_str(), static_cast<int>(got), static_cast<int>(total),
						static_cast<int>(got * 100 / total))));
			}
		});
		QEventLoop loop;
		connect(m_reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		connect(&progress, &QProgressDialog::canceled, m_reply, &QNetworkReply::abort);
		loop.exec();
		QNetworkReply* reply = m_reply;
		m_reply = nullptr;
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError)
		{
			*error = reply->error() == QNetworkReply::OperationCanceledError ? rs(IDS_STATUS_DOWNLOAD_CANCELLED) : reply->errorString();
			return false;
		}
		QFile out(target);
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(reply->readAll()) < 0)
		{
			*error = rs(IDS_STATUS_FILE_CANNOT_BE_WRITTEN);
			return false;
		}
		return true;
	}

	void download_selected()
	{
		const QString target_dir = qs(std::wstring(m_settings.get_dictionary_download_path()));
		if (!QDir().mkpath(target_dir))
		{
			MessageBox(this, rc_str(IDS_CANT_CREATE_DOWNLOAD_DIR).c_str(), rc_str(IDS_NO_DICTS_DOWNLOADED).c_str(), MB_OK | MB_ICONEXCLAMATION);
			return;
		}
		std::vector<int> chosen;
		for (int i = 0; i < m_list->count(); ++i)
			if (m_list->item(i)->checkState() == Qt::Checked)
				chosen.push_back(m_shown[i]);
		if (chosen.empty())
			return;
		m_busy = true;
		update_install_button();
		QProgressDialog progress(this);
		progress.setObjectName(QStringLiteral("DSpellCheckProgress"));
		progress.setWindowTitle(QStringLiteral("DSpellCheck"));
		progress.setMinimumDuration(0);
		progress.setAutoClose(false);
		progress.setAutoReset(false);
		progress.setRange(0, 0);
		progress.show();
		std::wstring message = rc_str(IDS_DICTS_COPIED);
		QString errors;
		int downloaded = 0;
		bool failure = false;
		for (int idx : chosen)
		{
			if (progress.wasCanceled())
				break;
			const auto& r = m_current[idx];
			const QString base = target_dir + QLatin1Char('/') + qs(r.name);
			if (QFileInfo::exists(base + QStringLiteral(".aff")) || QFileInfo::exists(base + QStringLiteral(".dic")))
			{
				if (MessageBox(this, wstring_printf(rc_str(IDS_DICT_PS_EXISTS_BODY).c_str(), r.title.c_str()).c_str(),
						rc_str(IDS_DICT_EXISTS_HEADER).c_str(), MB_YESNO) == IDNO)
					continue;
			}
			progress.setLabelText(qs(wstring_printf(rc_str(IDS_DOWNLOADING_PS).c_str(), r.title.c_str())));
			QString error;
			// to temporary names first: a cancelled or failed download leaves the installed one as it was
			const bool ok = download_to(r.aff_url, base + QStringLiteral(".aff.part"), progress, &error)
				&& download_to(r.dic_url, base + QStringLiteral(".dic.part"), progress, &error);
			if (ok)
			{
				for (const char* ext : {".aff", ".dic"})
				{
					const QString final_name = base + QString::fromUtf8(ext);
					QFile::remove(final_name);
					if (!QFile::rename(final_name + QStringLiteral(".part"), final_name))
						failure = true;
				}
				if (!failure)
				{
					++downloaded;
					message += r.title + L"\n";
					m_speller_container.get_hunspell_speller().dictionary_removed(ws(base));
				}
			}
			else
			{
				QFile::remove(base + QStringLiteral(".aff.part"));
				QFile::remove(base + QStringLiteral(".dic.part"));
				if (!error.isEmpty() && error != rs(IDS_STATUS_DOWNLOAD_CANCELLED))
					errors += qs(r.title) + QStringLiteral(": ") + error + QLatin1Char('\n');
				if (error == rs(IDS_STATUS_FILE_CANNOT_BE_WRITTEN))
					failure = true;
			}
		}
		progress.close();
		m_busy = false;
		if (failure)
			MessageBox(this, rc_str(IDS_CANT_WRITE_DICT_FILES).c_str(), rc_str(IDS_NO_DICTS_DOWNLOADED).c_str(), MB_OK | MB_ICONEXCLAMATION);
		else if (downloaded > 0)
		{
			auto text = message;
			if (!errors.isEmpty())
				text += rc_str(IDS_DOWNLOAD_ERRORS_ENCOUNTERED) + ws(errors);
			MessageBox(this, text.c_str(), rc_str(IDS_DICTS_DOWNLOADED).c_str(), MB_OK | MB_ICONINFORMATION);
		}
		else if (!errors.isEmpty())
			MessageBox(this, (rc_str(IDS_ZERO_DICTS_DOWNLOAD) + rc_str(IDS_DOWNLOAD_ERRORS_ENCOUNTERED) + ws(errors)).c_str(),
				rc_str(IDS_NO_DICTS_DOWNLOADED).c_str(), MB_OK | MB_ICONEXCLAMATION);
		{
			QSignalBlocker block(m_list);
			for (int i = 0; i < m_list->count(); ++i)
				m_list->item(i)->setCheckState(Qt::Unchecked);
		}
		update_install_button();
		m_settings.settings_changed();
	}

	const Settings& m_settings;
	const SpellerContainer& m_speller_container;
	QNetworkAccessManager m_net;
	QPointer<QNetworkReply> m_reply;
	bool m_busy = false;
	QComboBox* m_address = nullptr;
	QLabel* m_status = nullptr;
	QListWidget* m_list = nullptr;
	QCheckBox *m_install_system = nullptr, *m_show_only_known = nullptr;
	QPushButton* m_install = nullptr;
	std::vector<RemoteDictionary> m_current;
	std::vector<int> m_shown;
};

template <typename Dialog, typename... Args>
void run_modal(Args&&... args)
{
	auto* dlg = new Dialog(std::forward<Args>(args)..., QApplication::activeModalWidget() ? QApplication::activeModalWidget() : nplx_dsc_main_window());
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	track(dlg);
	dlg->exec();
}
} // namespace

// ------------------------------------------------------------------------------------------------------------------

void nplx_dsc_settings_dialog(const Settings& settings, const SpellerContainer& speller_container, NppInterface&)
{
	run_modal<SettingsDialog>(settings, speller_container);
}

void nplx_dsc_download_dictionaries_dialog(const Settings& settings, const SpellerContainer& speller_container)
{
	run_modal<DownloadDialog>(settings, speller_container);
}

void nplx_dsc_multiple_languages_dialog(const Settings& settings, const SpellerContainer& speller_container)
{
	QWidget* parent = QApplication::activeModalWidget() ? QApplication::activeModalWidget() : nplx_dsc_main_window();
	QDialog dlg(parent);
	track(&dlg);
	dlg.setObjectName(QStringLiteral("DSpellCheckChooseLanguages"));
	dlg.setWindowTitle(QStringLiteral("Choose Languages"));
	auto* lay = new QVBoxLayout(&dlg);
	auto* warn = new QLabel(QStringLiteral("Warning: Selecting too many languages may rise CPU usage. \nAlso language guessing for suggestions is not "
										   "working very good when multiple languages are selected."),
		&dlg);
	warn->setWordWrap(true);
	lay->addWidget(warn);
	auto* list = checked_list(&dlg, "languages");
	const auto langs = speller_container.get_available_languages();
	const auto selected = QString::fromStdWString(settings.get_active_multi_languages()).split(QLatin1Char('|'), Qt::SkipEmptyParts);
	for (const auto& lang : langs)
		add_checked(list, qs(lang.alias_name), selected.contains(qs(lang.orig_name)));
	lay->addWidget(list, 1);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	lay->addWidget(box);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	dlg.resize(360, 460);
	if (dlg.exec() != QDialog::Accepted)
		return;
	std::wstring buf;
	for (int i = 0; i < list->count() && i < static_cast<int>(langs.size()); ++i)
		if (list->item(i)->checkState() == Qt::Checked)
		{
			if (!buf.empty())
				buf += L"|";
			buf += langs[i].orig_name;
		}
	auto mut = settings.modify();
	mut->get_active_multi_languages() = buf;
	mut->get_active_language() = multiple_language_alias;
}

void nplx_dsc_remove_dictionaries_dialog(const Settings& settings, const SpellerContainer& speller_container)
{
	QWidget* parent = QApplication::activeModalWidget() ? QApplication::activeModalWidget() : nplx_dsc_main_window();
	QDialog dlg(parent);
	track(&dlg);
	dlg.setObjectName(QStringLiteral("DSpellCheckRemoveDictionaries"));
	dlg.setWindowTitle(QStringLiteral("Remove Dictionaries"));
	auto* lay = new QVBoxLayout(&dlg);
	lay->addWidget(new QLabel(QStringLiteral("Select Dictionaries for Removal:"), &dlg));
	auto* list = checked_list(&dlg, "dictionaries");
	lay->addWidget(list, 1);
	auto* remove_user = new QCheckBox(QStringLiteral("Remove Corresponding User Dictionaries"), &dlg);
	remove_user->setObjectName(QStringLiteral("removeUserDictionaries"));
	remove_user->setChecked(settings.data.remove_user_dictionaries);
	auto* remove_system = new QCheckBox(QStringLiteral("Remove Dictionaries installed for All Users"), &dlg);
	remove_system->setObjectName(QStringLiteral("removeSystemDictionaries"));
	remove_system->setChecked(settings.data.remove_system_dictionaries);
	lay->addWidget(remove_user);
	lay->addWidget(remove_system);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	lay->addWidget(box);
	auto fill = [&]() {
		list->clear();
		for (const auto& lang : speller_container.get_available_languages())
			add_checked(list, qs(lang.alias_name) + (lang.for_all_users ? QStringLiteral(" [!For All Users]") : QString()), false);
	};
	fill();
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, [&]() {
		{
			auto mut = settings.modify();
			mut->data.remove_user_dictionaries = remove_user->isChecked();
			mut->data.remove_system_dictionaries = remove_system->isChecked();
		}
		// upstream's remove_selected
		int count = 0;
		bool need_single_reset = false, need_multi_reset = false;
		const auto langs = speller_container.get_available_languages();
		for (int i = 0; i < list->count() && i < static_cast<int>(langs.size()); ++i)
		{
			if (list->item(i)->checkState() != Qt::Checked)
				continue;
			for (int j = 0; j < 1 + (settings.data.remove_system_dictionaries ? 1 : 0); ++j)
			{
				std::wstring base = (j == 0 ? settings.data.hunspell_user_path : settings.data.hunspell_system_path) + L"/" + langs[i].orig_name;
				bool success = WinApi::delete_file((base + L".aff").c_str());
				success = WinApi::delete_file((base + L".dic").c_str()) && success;
				if (settings.data.remove_user_dictionaries)
					WinApi::delete_file((base + L".usr").c_str());
				if (success)
				{
					bool single = false, multi = false;
					speller_container.get_hunspell_speller().update_on_dic_removal(base.data(), single, multi);
					need_single_reset |= single;
					need_multi_reset |= multi;
					++count;
				}
			}
		}
		if (count > 0)
		{
			settings.settings_changed();
			MessageBox(&dlg, wstring_printf(rc_str(IDS_PD_DICTIONARIES_REMOVED).c_str(), count).c_str(), L"Dictionaries were removed", MB_OK | MB_ICONINFORMATION);
		}
		if (need_single_reset)
		{
			auto s = settings.modify();
			s->reset_hunspell_lang_to_default();
		}
		if (need_multi_reset)
		{
			auto s = settings.modify();
			s->data.speller_multi_languages[SpellerId::hunspell] = L"";
		}
		dlg.accept();
	});
	dlg.resize(360, 500);
	dlg.exec();
}

void nplx_dsc_connection_settings_dialog(const Settings& settings, QWidget* parent)
{
	QDialog dlg(parent);
	track(&dlg);
	dlg.setObjectName(QStringLiteral("DSpellCheckConnectionSettings"));
	dlg.setWindowTitle(QStringLiteral("Connection Settings"));
	auto* lay = new QVBoxLayout(&dlg);
	auto* passive = new QCheckBox(QStringLiteral("Use Passive Mode for FTP Connection"), &dlg);
	passive->setObjectName(QStringLiteral("ftpPassive"));
	passive->setChecked(settings.data.ftp_use_passive_mode);
	passive->setEnabled(false); // NPLX: no FTP
	passive->setToolTip(QStringLiteral("FTP isn't supported in NotePadLX"));
	lay->addWidget(passive);
	auto* row = new QHBoxLayout();
	auto* use_proxy = new QCheckBox(QStringLiteral("Use Proxy"), &dlg);
	use_proxy->setObjectName(QStringLiteral("useProxy"));
	use_proxy->setChecked(settings.data.use_proxy);
	auto* type = new QComboBox(&dlg);
	type->setObjectName(QStringLiteral("proxyType"));
	for (auto t : enum_range<ProxyType>())
		type->addItem(qs(gui_string(t)), static_cast<int>(t));
	type->setCurrentIndex(type->findData(static_cast<int>(settings.data.proxy_type)));
	row->addWidget(use_proxy);
	row->addWidget(type, 1);
	lay->addLayout(row);
	auto* group = new QGroupBox(QStringLiteral("Proxy Settings"), &dlg);
	auto* gl = new QGridLayout(group);
	auto* host_name = new QLineEdit(qs(settings.data.proxy_host_name), group);
	host_name->setObjectName(QStringLiteral("hostName"));
	auto* port = new QLineEdit(QString::number(settings.data.proxy_port), group);
	port->setObjectName(QStringLiteral("port"));
	port->setValidator(new QIntValidator(0, 65535, port));
	auto* anonymous = new QCheckBox(QStringLiteral("Anonymous Login"), group);
	anonymous->setObjectName(QStringLiteral("anonymous"));
	anonymous->setChecked(settings.data.proxy_is_anonymous);
	auto* login = new QGroupBox(QStringLiteral("Login Info"), group);
	auto* ll = new QFormLayout(login);
	auto* user = new QLineEdit(qs(settings.data.proxy_user_name), login);
	user->setObjectName(QStringLiteral("userName"));
	auto* password = new QLineEdit(qs(settings.data.proxy_password), login);
	password->setObjectName(QStringLiteral("password"));
	password->setEchoMode(QLineEdit::Password);
	ll->addRow(QStringLiteral("Username:"), user);
	ll->addRow(QStringLiteral("Password:"), password);
	gl->addWidget(new QLabel(QStringLiteral("Host Name:"), group), 0, 0);
	gl->addWidget(host_name, 0, 1, 1, 3);
	gl->addWidget(anonymous, 1, 0, 1, 2);
	gl->addWidget(new QLabel(QStringLiteral("Port:"), group), 1, 2);
	gl->addWidget(port, 1, 3);
	gl->addWidget(login, 2, 0, 1, 4);
	lay->addWidget(group);
	auto update = [=]() {
		group->setEnabled(use_proxy->isChecked());
		type->setEnabled(use_proxy->isChecked());
		login->setEnabled(!anonymous->isChecked());
	};
	QObject::connect(use_proxy, &QCheckBox::toggled, &dlg, update);
	QObject::connect(anonymous, &QCheckBox::toggled, &dlg, update);
	update();
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	lay->addWidget(box);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	auto mut = settings.modify();
	mut->data.use_proxy = use_proxy->isChecked();
	mut->data.proxy_type = static_cast<ProxyType>(type->currentData().toInt());
	mut->data.proxy_host_name = ws(host_name->text());
	mut->data.proxy_port = port->text().toInt();
	mut->data.proxy_is_anonymous = anonymous->isChecked();
	mut->data.proxy_user_name = ws(user->text());
	mut->data.proxy_password = ws(password->text());
}

void nplx_dsc_aspell_options_dialog(const Settings& settings, const SpellerContainer& speller_container, QWidget* parent)
{
	QDialog dlg(parent);
	track(&dlg);
	dlg.setObjectName(QStringLiteral("DSpellCheckAspellOptions"));
	dlg.setWindowTitle(QStringLiteral("Aspell Options"));
	auto* lay = new QVBoxLayout(&dlg);
	auto* group = new QGroupBox(QStringLiteral("Personal Dictionary Path"), &dlg);
	auto* gl = new QHBoxLayout(group);
	const auto current = settings.data.aspell_personal_dictionary_path.empty() ? speller_container.get_aspell_default_personal_dictionary_path()
																			   : settings.data.aspell_personal_dictionary_path;
	auto* path = new QLineEdit(qs(current), group);
	path->setObjectName(QStringLiteral("personalPath"));
	auto* browse = new QPushButton(QStringLiteral("..."), group);
	browse->setObjectName(QStringLiteral("browse"));
	gl->addWidget(path, 1);
	gl->addWidget(browse);
	lay->addWidget(group);
	auto* run_together = new QCheckBox(QStringLiteral("Allow Run-Together Words"), &dlg);
	run_together->setObjectName(QStringLiteral("runTogether"));
	run_together->setChecked(settings.data.aspell_allow_run_together_words);
	lay->addWidget(run_together);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	lay->addWidget(box);
	QObject::connect(browse, &QPushButton::clicked, &dlg, [&]() {
		const QString d = QFileDialog::getExistingDirectory(&dlg, rs(IDS_PICK_A_DIRECTORY), path->text());
		if (!d.isEmpty())
			path->setText(d);
	});
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	auto mut = settings.modify();
	mut->data.aspell_personal_dictionary_path = ws(path->text());
	mut->data.aspell_allow_run_together_words = run_together->isChecked();
}

void nplx_dsc_close_dialogs()
{
	for (const auto& d : g_open_dialogs)
		if (d)
			d->reject();
	g_open_dialogs.clear();
}
