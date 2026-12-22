/*
This file is part of Papyrus Plugin for Notepad++.

Copyright (C) 2016 - 2017 Tschilkroete <tschilkroete@gmail.com> (original author)
Copyright (C) 2021 blu3mania <blu3mania@hotmail.com>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// Papyrus Script Lexer 1.2.2 (https://github.com/blu3mania/npp-papyrus), ported to NotePadLX (Linux).
// NPLX: upstream's lexer, keyword matcher, error annotator and settings are in upstream/ (portable C++ on a small
// Win32 shim, nplx_win32.hpp). This file is the rest, in Qt:
//  - Plugin.cpp / PluginDefinition.cpp / LexerDefinition.cpp: menus, notifications and exports, as upstream. The
//    "Advanced" submenu is a QMenu set on the Advanced item (upstream: ModifyMenu with NPPM_ALLOCATECMDID ids).
//  - Compiler.cpp: QProcess in place of CreateProcess + pipes on a thread, with the same arguments, error parsing
//    and PEX anonymization. The compiler path is run as a program; PapyrusCompiler.exe is a Windows program, so on
//    Linux point "Compiler path" at a wrapper script that runs it (for example under Wine or Proton).
//  - Game.cpp: the game folders come from the Steam libraries of the user (~/.local/share/Steam,
//    ~/.steam/steam and the Flatpak Steam) in place of the Windows registry.
//  - ErrorsWindow / SettingsDialog / AboutDialog: Qt widgets with upstream's texts, tabs and live updates. The
//    settings dialog is modal; closing it validates and saves, as upstream's close did.
//  - copying files (styles reset, auto completion, function list) shows upstream's manual-copy message when a
//    folder is not writable, in place of running COPY with UAC elevation. Auto completion goes to NotePadLX's data
//    folder (where it reads autoCompletion/), the function list to the user's functionList folder; a missing
//    overrideMap.xml there is first copied from the installed one (Notepad++ does that on its first start).
//  - NotePadLX copies Papyrus.xml (the light styles) to the plugins config folder before setInfo, so on a first start
//    in dark mode the dark styles come from Advanced > Reset Lexer styles (upstream picked them at that first copy).
//  - jumping to an error of the document already shown goes to the line at once (upstream waited for a buffer
//    activation that does not come for the current document).

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "nplx_win32.hpp"
#include "PluginDockingQt.h"

#include "Common/FileSystemUtil.hpp"
#include "Common/Game.hpp"
#include "Common/Logger.hpp"
#include "Common/StringUtil.hpp"
#include "Common/Version.hpp"
#include "CompilationErrorHandling/Error.hpp"
#include "CompilationErrorHandling/ErrorAnnotator.hpp"
#include "Compiler/CompilationRequest.hpp"
#include "Compiler/CompilerSettings.hpp"
#include "KeywordMatcher/KeywordMatcher.hpp"
#include "Lexer/Lexer.hpp"
#include "Lexer/LexerData.hpp"
#include "Settings/Settings.hpp"
#include "Settings/SettingsStorage.hpp"
#include "UI/UIParameters.hpp"

#include "ILexer.h"
#include "Lexilla.h"

#define PLUGIN_NAME L"Papyrus"
#define PLUGIN_VERSION L"1.2.2"

namespace papyrus {

  // Static variables shared with Lexer
  std::unique_ptr<LexerData> lexerData;

  // ---- Game.cpp: installationPath, from the Steam libraries (upstream: the registry)
  namespace game {

    std::wstring installationPath(Game game) {
      QString folder;
      switch (game) {
        case Game::Skyrim: folder = QStringLiteral("Skyrim"); break;
        case Game::SkyrimSE: folder = QStringLiteral("Skyrim Special Edition"); break;
        case Game::Fallout4: folder = QStringLiteral("Fallout 4"); break;
        default: throw std::invalid_argument("Should not get here -- unrecognized game");
      }
      const QString home = QDir::homePath();
      QString dataHome = qEnvironmentVariable("XDG_DATA_HOME");
      if (dataHome.isEmpty()) {
        dataHome = home + QStringLiteral("/.local/share");
      }
      const QStringList libraries {
        dataHome + QStringLiteral("/Steam/steamapps/common"),
        home + QStringLiteral("/.steam/steam/steamapps/common"),
        home + QStringLiteral("/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common")
      };
      for (const QString& library : libraries) {
        const QString path = library + QLatin1Char('/') + folder;
        if (QFileInfo(path).isDir()) {
          return (QDir(path).absolutePath() + QLatin1Char('/')).toStdWString(); // upstream's "Installed Path" ends with a separator
        }
      }
      return std::wstring();
    }

  } // namespace game

  namespace {

    using nplx::host;
    using Game = game::Game;

    QString q(const std::wstring& text) { return QString::fromStdWString(text); }
    std::wstring w(const QString& text) { return text.toStdWString(); }

    QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

    // the folder of Papyrus.so (upstream: <plugins home>/Papyrus)
    QString pluginDir() {
      Dl_info info {};
      if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname) {
        return QString();
      }
      return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
    }

    QString configPath() { return QString::fromStdString(host().pluginsConfigDir()); }

    void messageBox(QWidget* parent, const QString& text, const QString& title, QMessageBox::Icon icon) {
      QMessageBox box(icon, title, text, QMessageBox::Ok, parent ? parent : mainWindow());
      box.setObjectName(QStringLiteral("PapyrusMessage"));
      box.exec();
    }

    void pluginMessage(const QString& text, QMessageBox::Icon icon = QMessageBox::Information) {
      messageBox(nullptr, text, q(PLUGIN_NAME L" plugin"), icon);
    }

    void setStatus(const std::wstring& text) { host().setStatus(nplx::narrow(text)); }

    // COLORREF (0x00BBGGRR) <-> QColor
    QColor toQColor(COLORREF color) { return QColor(color & 0xFF, (color >> 8) & 0xFF, (color >> 16) & 0xFF); }
    COLORREF toColorRef(const QColor& color) { return RGB(color.red(), color.green(), color.blue()); }

    // ---- ErrorsWindow.cpp: the "Papyrus Script Errors" panel at the bottom
    class ErrorsWindow : public QWidget {
      public:
        std::function<void(const Error&)> jumpToError;

        ErrorsWindow() {
          setObjectName(QStringLiteral("PapyrusErrors"));
          auto* layout = new QVBoxLayout(this);
          layout->setContentsMargins(2, 2, 2, 0);
          listView = new QTreeWidget;
          listView->setObjectName(QStringLiteral("errorsList"));
          listView->setRootIsDecorated(false);
          listView->setSelectionMode(QAbstractItemView::SingleSelection);
          listView->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Message"), QStringLiteral("Line"), QStringLiteral("Col")});
          listView->header()->setSectionsMovable(false);
          listView->header()->setSectionResizeMode(1, QHeaderView::Stretch);
          listView->header()->setStretchLastSection(false);
          listView->setColumnWidth(0, 180);
          listView->setColumnWidth(2, 45);
          listView->setColumnWidth(3, 45);
          layout->addWidget(listView);
          QObject::connect(listView, &QTreeWidget::itemDoubleClicked, listView, [this](QTreeWidgetItem* item) {
            const int index = listView->indexOfTopLevelItem(item);
            if (index >= 0 && index < static_cast<int>(errors.size()) && jumpToError) {
              const Error error = errors[static_cast<size_t>(index)];
              jumpToError(error);
            }
          });

          dock.hClient = this;
          dock.pszName = "Papyrus Script Errors";
          dock.dlgID = -1;
          dock.uMask = DWS_DF_CONT_BOTTOM;
          dock.pszModuleName = "Papyrus.so";
          host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
          host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
        }

        void show(const std::vector<Error>& compilationErrors) {
          errors = compilationErrors;
          for (const Error& error : errors) {
            auto* item = new QTreeWidgetItem(listView);
            item->setText(0, QFileInfo(q(error.file)).fileName());
            item->setText(1, q(error.message));
            item->setText(2, QString::number(error.line));
            item->setText(3, QString::number(error.column));
          }
          host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
        }

        void hide() { host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this))); }

        void clear() {
          listView->clear();
          errors.clear();
        }

      private:
        DockedWidgetData dock;
        QTreeWidget* listView {};
        std::vector<Error> errors;
    };

    // ---- a colour button (upstream: Notepad++'s ColourPicker)
    class ColorButton : public QPushButton {
      public:
        std::function<void(COLORREF)> changed;

        ColorButton(const QString& name, QWidget* parent = nullptr) : QPushButton(parent) {
          setObjectName(name);
          setFixedSize(40, 22);
          QObject::connect(this, &QPushButton::clicked, this, [this] {
            QColorDialog dialog(toQColor(colour), window());
            dialog.setObjectName(QStringLiteral("PapyrusColorDialog"));
            if (dialog.exec() == QDialog::Accepted) {
              setColour(toColorRef(dialog.selectedColor()));
              if (changed) {
                changed(colour);
              }
            }
          });
        }

        void setColour(COLORREF value) {
          colour = value;
          QPixmap pixmap(28, 14);
          pixmap.fill(toQColor(colour));
          setIcon(QIcon(pixmap));
          setIconSize(pixmap.size());
        }

        COLORREF getColour() const { return colour; }

      private:
        COLORREF colour {0};
    };

    const QStringList indicatorStyles {
      QStringLiteral("Plain underline"),
      QStringLiteral("Squiggle underline"),
      QStringLiteral("Line of T shapes"),
      QStringLiteral("Diagonal hatching"),
      QStringLiteral("Strike out"),
      QStringLiteral("Hidden"),
      QStringLiteral("Rectangle box"),
      QStringLiteral("Filled round box"),
      QStringLiteral("Filled straight box"),
      QStringLiteral("Dashed underline"),
      QStringLiteral("Dotted underline"),
      QStringLiteral("Smaller squiggle underline"),
      QStringLiteral("Dotted rectangle box"),
      QStringLiteral("Alternative squiggle underline"),
      QStringLiteral("Thick composition underline"),
      QStringLiteral("Thin composition underline"),
      QStringLiteral("Filled full box"),
      QStringLiteral("Text fore color"),
      QStringLiteral("Triangle"),
      QStringLiteral("Alternative triangle"),
      QStringLiteral("Gradient"),
      QStringLiteral("Alternative gradient")
    };

    // ---- SettingsDialog.cpp
    class SettingsDialog : public QDialog {
      public:
        SettingsDialog(Settings& settings, std::function<void()> settingsUpdatedFunc)
          : QDialog(mainWindow()), settings(settings), settingsUpdatedFunc(std::move(settingsUpdatedFunc)) {
          setObjectName(QStringLiteral("PapyrusSettings"));
          setWindowTitle(QStringLiteral("Papyrus Plugin Settings"));
          auto* layout = new QVBoxLayout(this);
          tabs = new QTabWidget;
          tabs->setObjectName(QStringLiteral("tabs"));
          layout->addWidget(tabs);
          auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
          buttons->button(QDialogButtonBox::Close)->setObjectName(QStringLiteral("close"));
          QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
          layout->addWidget(buttons);

          tabs->addTab(createLexerTab(), QStringLiteral("Lexer"));
          tabs->addTab(createKeywordMatcherTab(), QStringLiteral("Keyword Matcher"));
          tabs->addTab(createErrorAnnotatorTab(), QStringLiteral("Error Annotator"));
          tabs->addTab(createCompilerTab(), QStringLiteral("Compiler"));
          for (int i = std::to_underlying(Game::Auto) + 1; i < static_cast<int>(game::games.size()); ++i) {
            auto game = static_cast<Game>(i);
            if (settings.compilerSettings.gameSettings(game).enabled) {
              addGameTab(game);
            }
          }
          tabs->setCurrentIndex(0);
        }

        // upstream handleCloseMessage: the dialog closes only when the settings are valid
        void done(int result) override {
          if (saveSettings()) {
            QDialog::done(result);
          }
        }

      private:
        enum class Group { ClassLink, Hover, Matcher, Annotation, Indication, GameAuto };

        struct GameTab {
          QWidget* page {};
          QLineEdit* installPath {};
          QLineEdit* compilerPath {};
          QPlainTextEdit* importDirectories {};
          QLineEdit* outputDirectory {};
          QLineEdit* flagFile {};
          QCheckBox* anonymize {};
          QCheckBox* optimize {};
          QCheckBox* release {};
          QCheckBox* final {};
        };

        struct GameRow {
          QRadioButton* radio {};
          QPushButton* toggle {};
          QPushButton* configure {};
        };

        static QCheckBox* checkBox(const QString& text, const char* name, bool checked, const QString& toolTip = QString()) {
          auto* box = new QCheckBox(text);
          box->setObjectName(QString::fromLatin1(name));
          box->setChecked(checked);
          if (!toolTip.isEmpty()) {
            box->setToolTip(toolTip);
          }
          return box;
        }

        static QComboBox* styleDropdown(const char* name, int selected) {
          auto* combo = new QComboBox;
          combo->setObjectName(QString::fromLatin1(name));
          combo->addItems(indicatorStyles);
          combo->setCurrentIndex(selected);
          return combo;
        }

        QWidget* createLexerTab() {
          auto* page = new QWidget;
          auto* layout = new QVBoxLayout(page);
          auto* group = new QGroupBox(QStringLiteral("Papyrus Script Lexer"));
          auto* grid = new QGridLayout(group);
          const LexerSettings& lexer = settings.lexerSettings;

          foldMiddle = checkBox(QStringLiteral("Fold on Else and ElseIf"), "foldMiddle", lexer.enableFoldMiddle,
            QStringLiteral("When enabled, If/Else/ElseIf blocks are folded separately. When disabled, only If blocks are folded until terminated by EndIf."));
          QObject::connect(foldMiddle, &QCheckBox::clicked, this, [this](bool on) { settings.lexerSettings.enableFoldMiddle = on; });
          grid->addWidget(foldMiddle, 0, 0, 1, 4);

          classNameCaching = checkBox(QStringLiteral("Enable class names caching"), "classNameCaching", lexer.enableClassNameCache,
            QStringLiteral("When a script file references another script (a.k.a. class), the file name is checked every time. Enabling this option will cache the check result to reduce I/O operation.\n"
                           "Caveat: when a new class is saved to the import directory it won't be reflected, so current file needs to be reloaded. This can be fixed by toggling off this option then toggling it back on."));
          grid->addWidget(classNameCaching, 1, 0, 1, 4);

          classLink = checkBox(QStringLiteral("Style class names as links when mouse hovers over"), "classLink", lexer.enableClassLink,
            QStringLiteral("When enabled, referenced script (class) file can be opened by mouse double clicking while holding down the configured keyboard modifier."));
          QObject::connect(classLink, &QCheckBox::clicked, this, [this](bool on) {
            settings.lexerSettings.enableClassLink = on;
            enableGroup(Group::ClassLink, on);
          });
          grid->addWidget(classLink, 2, 0, 1, 4);

          auto* linkRow = new QHBoxLayout;
          linkRow->setContentsMargins(16, 0, 0, 0);
          classLinkUnderline = checkBox(QStringLiteral("Show underline"), "classLinkUnderline", lexer.classLinkUnderline);
          QObject::connect(classLinkUnderline, &QCheckBox::clicked, this, [this](bool on) { settings.lexerSettings.classLinkUnderline = on; });
          linkRow->addWidget(classLinkUnderline);
          classLinkFgLabel = new QLabel(QStringLiteral("Foreground color:"));
          linkRow->addWidget(classLinkFgLabel);
          classLinkFgColor = new ColorButton(QStringLiteral("classLinkForegroundColor"));
          classLinkFgColor->setColour(lexer.classLinkForegroundColor);
          classLinkFgColor->changed = [this](COLORREF c) { settings.lexerSettings.classLinkForegroundColor = c; };
          linkRow->addWidget(classLinkFgColor);
          classLinkBgLabel = new QLabel(QStringLiteral("Background color:"));
          linkRow->addWidget(classLinkBgLabel);
          classLinkBgColor = new ColorButton(QStringLiteral("classLinkBackgroundColor"));
          classLinkBgColor->setColour(lexer.classLinkBackgroundColor);
          classLinkBgColor->changed = [this](COLORREF c) { settings.lexerSettings.classLinkBackgroundColor = c; };
          linkRow->addWidget(classLinkBgColor);
          linkRow->addStretch();
          grid->addLayout(linkRow, 3, 0, 1, 4);

          auto* modifierRow = new QHBoxLayout;
          modifierRow->setContentsMargins(16, 0, 0, 0);
          classLinkModifierLabel = new QLabel(QStringLiteral("Required key modifier to activate:"));
          modifierRow->addWidget(classLinkModifierLabel);
          modifierShift = checkBox(QStringLiteral("Shift"), "modifierShift", lexer.classLinkClickModifier & SCMOD_SHIFT);
          modifierCtrl = checkBox(QStringLiteral("Ctrl"), "modifierCtrl", lexer.classLinkClickModifier & SCMOD_CTRL);
          modifierAlt = checkBox(QStringLiteral("Alt"), "modifierAlt", lexer.classLinkClickModifier & SCMOD_ALT);
          modifierRow->addWidget(modifierShift);
          modifierRow->addWidget(modifierCtrl);
          modifierRow->addWidget(modifierAlt);
          modifierRow->addStretch();
          grid->addLayout(modifierRow, 4, 0, 1, 4);

          hover = checkBox(QStringLiteral("Enable hover support"), "hover", lexer.enableHover);
          QObject::connect(hover, &QCheckBox::clicked, this, [this](bool on) {
            settings.lexerSettings.enableHover = on;
            enableGroup(Group::Hover, on);
          });
          grid->addWidget(hover, 5, 0, 1, 4);
          auto* hoverRow = new QHBoxLayout;
          hoverRow->setContentsMargins(16, 0, 0, 0);
          hoverProperty = checkBox(QStringLiteral("Property"), "hoverProperty", lexer.enabledHoverCategories & HOVER_CATEGORY_PROPERTY);
          hoverRow->addWidget(hoverProperty);
          hoverRow->addStretch();
          grid->addLayout(hoverRow, 6, 0, 1, 4);
          auto* delayRow = new QHBoxLayout;
          delayRow->setContentsMargins(16, 0, 0, 0);
          hoverDelayLabel = new QLabel(QStringLiteral("Hover delay (in ms):"));
          delayRow->addWidget(hoverDelayLabel);
          hoverDelay = new QLineEdit(QString::number(lexer.hoverDelay));
          hoverDelay->setObjectName(QStringLiteral("hoverDelay"));
          hoverDelay->setMaximumWidth(60);
          delayRow->addWidget(hoverDelay);
          delayRow->addStretch();
          grid->addLayout(delayRow, 7, 0, 1, 4);
          layout->addWidget(group);

          auto* styler = new QLabel(QStringLiteral("To configure lexer's styles, please use NotePadLX's <a href=\"styler\">Style Configurator</a>. Select Papyrus Script from Language list"));
          styler->setObjectName(QStringLiteral("stylerConfigLink"));
          QObject::connect(styler, &QLabel::linkActivated, this, [] { host().npp(NPPM_MENUCOMMAND, 0, IDM_LANGSTYLE_CONFIG_DLG); });
          layout->addWidget(styler);
          layout->addStretch();

          enableGroup(Group::ClassLink, lexer.enableClassLink);
          enableGroup(Group::Hover, lexer.enableHover);
          return page;
        }

        QWidget* createKeywordMatcherTab() {
          auto* page = new QWidget;
          auto* layout = new QVBoxLayout(page);
          const KeywordMatcherSettings& matcherSettings = settings.keywordMatcherSettings;
          matcher = checkBox(QStringLiteral("Enable keyword matching"), "matcher", matcherSettings.enableKeywordMatching,
            QStringLiteral("Highlight matching keyword pair when cursor is at one of the words in the pair. When matching If/EndIf pair, Else/ElseIf can also be optionally included in the match."));
          QObject::connect(matcher, &QCheckBox::clicked, this, [this](bool on) {
            settings.keywordMatcherSettings.enableKeywordMatching = on;
            enableGroup(Group::Matcher, on);
          });
          layout->addWidget(matcher);
          keywordsLabel = new QLabel(QStringLiteral("Select keywords to match"));
          keywordsLabel->setContentsMargins(12, 0, 0, 0);
          layout->addWidget(keywordsLabel);
          auto* grid = new QGridLayout;
          grid->setContentsMargins(24, 0, 0, 0);
          const int enabled = matcherSettings.enabledKeywords;
          const std::vector<std::tuple<const char*, const char*, int>> keywords {
            {"Function/EndFunction", "keywordFunction", KEYWORD_FUNCTION}, {"State/EndState", "keywordState", KEYWORD_STATE}, {"Event/EndEvent", "keywordEvent", KEYWORD_EVENT},
            {"Property/EndProperty", "keywordProperty", KEYWORD_PROPERTY}, {"Group/EndGroup", "keywordGroup", KEYWORD_GROUP}, {"Struct/EndStruct", "keywordStruct", KEYWORD_STRUCT},
            {"If/EndIf", "keywordIf", KEYWORD_IF}, {"Include Else/ElseIf", "keywordElse", KEYWORD_ELSE}, {"While/EndWhile", "keywordWhile", KEYWORD_WHILE}
          };
          for (size_t i = 0; i < keywords.size(); ++i) {
            const auto& [text, name, flag] = keywords[i];
            QCheckBox* box = checkBox(QString::fromLatin1(text), name, enabled & flag);
            keywordBoxes.push_back({box, flag});
            grid->addWidget(box, static_cast<int>(i / 3), static_cast<int>(i % 3));
            QObject::connect(box, &QCheckBox::clicked, this, [this, flag](bool) {
              if (flag == KEYWORD_IF) {
                // Enable/disable Else/ElseIf support based on If/EndIf support.
                const bool allowIf = keywordBox(KEYWORD_IF)->isChecked();
                keywordBox(KEYWORD_ELSE)->setEnabled(allowIf);
                if (!allowIf) {
                  keywordBox(KEYWORD_ELSE)->setChecked(false);
                }
              }
              updateEnabledKeywords();
            });
          }
          layout->addLayout(grid);

          const QString indicatorTip = QStringLiteral("Choose a number between 9 and 20. It is recommended to try auto allocation first. However, since there are only 12 possible indicator IDs, the auto allocation may fail, in which case the assigned ID here will be used.\n"
            "Of course it means there will be conflicts, but there is no way to workaround it. Also, keep in mind other plugins may use hardcoded indicator IDs, so even with an auto allocated ID there is no guarantee there won't be conflicts. Try to remove unused plugins if it's a concern.");
          auto* form = new QGridLayout;
          form->setContentsMargins(12, 8, 0, 0);
          matcherIndicatorLabel = new QLabel(QStringLiteral("Indicator ID:"));
          matcherIndicatorLabel->setToolTip(indicatorTip);
          form->addWidget(matcherIndicatorLabel, 0, 0);
          matcherIndicatorID = new QLineEdit(QString::number(matcherSettings.defaultIndicatorID));
          matcherIndicatorID->setObjectName(QStringLiteral("matcherIndicatorID"));
          matcherIndicatorID->setMaximumWidth(60);
          form->addWidget(matcherIndicatorID, 0, 1);
          matcherAutoAllocate = checkBox(QStringLiteral("Try auto allocation first"), "matcherAutoAllocate", matcherSettings.autoAllocateIndicatorID);
          QObject::connect(matcherAutoAllocate, &QCheckBox::clicked, this, [this](bool on) { settings.keywordMatcherSettings.autoAllocateIndicatorID = on; });
          form->addWidget(matcherAutoAllocate, 0, 2, 1, 2);
          matchedStyleLabel = new QLabel(QStringLiteral("Matched Style:"));
          form->addWidget(matchedStyleLabel, 1, 0);
          matchedStyle = styleDropdown("matchedStyle", matcherSettings.matchedIndicatorStyle);
          QObject::connect(matchedStyle, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) settings.keywordMatcherSettings.matchedIndicatorStyle = i; });
          form->addWidget(matchedStyle, 1, 1);
          matchedFgLabel = new QLabel(QStringLiteral("Foreground color:"));
          form->addWidget(matchedFgLabel, 1, 2);
          matchedFgColor = new ColorButton(QStringLiteral("matchedIndicatorForegroundColor"));
          matchedFgColor->setColour(matcherSettings.matchedIndicatorForegroundColor);
          matchedFgColor->changed = [this](COLORREF c) { settings.keywordMatcherSettings.matchedIndicatorForegroundColor = c; };
          form->addWidget(matchedFgColor, 1, 3);
          unmatchedStyleLabel = new QLabel(QStringLiteral("Unmatched Style:"));
          form->addWidget(unmatchedStyleLabel, 2, 0);
          unmatchedStyle = styleDropdown("unmatchedStyle", matcherSettings.unmatchedIndicatorStyle);
          QObject::connect(unmatchedStyle, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) settings.keywordMatcherSettings.unmatchedIndicatorStyle = i; });
          form->addWidget(unmatchedStyle, 2, 1);
          unmatchedFgLabel = new QLabel(QStringLiteral("Foreground color:"));
          form->addWidget(unmatchedFgLabel, 2, 2);
          unmatchedFgColor = new ColorButton(QStringLiteral("unmatchedIndicatorForegroundColor"));
          unmatchedFgColor->setColour(matcherSettings.unmatchedIndicatorForegroundColor);
          unmatchedFgColor->changed = [this](COLORREF c) { settings.keywordMatcherSettings.unmatchedIndicatorForegroundColor = c; };
          form->addWidget(unmatchedFgColor, 2, 3);
          form->setColumnStretch(4, 1);
          layout->addLayout(form);
          layout->addStretch();
          enableGroup(Group::Matcher, matcherSettings.enableKeywordMatching);
          return page;
        }

        QWidget* createErrorAnnotatorTab() {
          auto* page = new QWidget;
          auto* layout = new QVBoxLayout(page);
          const ErrorAnnotatorSettings& annotator = settings.errorAnnotatorSettings;

          auto* annotationGroup = new QGroupBox(QStringLiteral("Annotation"));
          auto* annotationLayout = new QVBoxLayout(annotationGroup);
          enableAnnotation = checkBox(QStringLiteral("Enable error annotation"), "enableAnnotation", annotator.enableAnnotation,
            QStringLiteral("Show annotations under error lines. They are inside a round box. When there are multiple errors on the same line, they are grouped in the same annotation box."));
          QObject::connect(enableAnnotation, &QCheckBox::clicked, this, [this](bool on) {
            settings.errorAnnotatorSettings.enableAnnotation = on;
            enableGroup(Group::Annotation, on);
          });
          annotationLayout->addWidget(enableAnnotation);
          auto* annotationRow = new QHBoxLayout;
          annotationRow->setContentsMargins(16, 0, 0, 0);
          annotationFgLabel = new QLabel(QStringLiteral("Foreground color:"));
          annotationRow->addWidget(annotationFgLabel);
          annotationFgColor = new ColorButton(QStringLiteral("annotationForegroundColor"));
          annotationFgColor->setColour(annotator.annotationForegroundColor);
          annotationFgColor->changed = [this](COLORREF c) { settings.errorAnnotatorSettings.annotationForegroundColor = c; };
          annotationRow->addWidget(annotationFgColor);
          annotationBgLabel = new QLabel(QStringLiteral("Background color:"));
          annotationRow->addWidget(annotationBgLabel);
          annotationBgColor = new ColorButton(QStringLiteral("annotationBackgroundColor"));
          annotationBgColor->setColour(annotator.annotationBackgroundColor);
          annotationBgColor->changed = [this](COLORREF c) { settings.errorAnnotatorSettings.annotationBackgroundColor = c; };
          annotationRow->addWidget(annotationBgColor);
          annotationItalic = checkBox(QStringLiteral("Italic"), "annotationItalic", annotator.isAnnotationItalic);
          QObject::connect(annotationItalic, &QCheckBox::clicked, this, [this](bool on) { settings.errorAnnotatorSettings.isAnnotationItalic = on; });
          annotationRow->addWidget(annotationItalic);
          annotationBold = checkBox(QStringLiteral("Bold"), "annotationBold", annotator.isAnnotationBold);
          QObject::connect(annotationBold, &QCheckBox::clicked, this, [this](bool on) { settings.errorAnnotatorSettings.isAnnotationBold = on; });
          annotationRow->addWidget(annotationBold);
          annotationRow->addStretch();
          annotationLayout->addLayout(annotationRow);
          layout->addWidget(annotationGroup);

          auto* indicatorGroup = new QGroupBox(QStringLiteral("Indication"));
          auto* indicatorLayout = new QVBoxLayout(indicatorGroup);
          enableIndication = checkBox(QStringLiteral("Enable error indication"), "enableIndication", annotator.enableIndication,
            QStringLiteral("Show indications where errors happen."));
          QObject::connect(enableIndication, &QCheckBox::clicked, this, [this](bool on) {
            settings.errorAnnotatorSettings.enableIndication = on;
            enableGroup(Group::Indication, on);
          });
          indicatorLayout->addWidget(enableIndication);
          auto* grid = new QGridLayout;
          grid->setContentsMargins(16, 0, 0, 0);
          errorIndicatorLabel = new QLabel(QStringLiteral("Indicator ID:"));
          errorIndicatorLabel->setToolTip(matcherIndicatorLabel->toolTip());
          grid->addWidget(errorIndicatorLabel, 0, 0);
          errorIndicatorID = new QLineEdit(QString::number(annotator.defaultIndicatorID));
          errorIndicatorID->setObjectName(QStringLiteral("errorIndicatorID"));
          errorIndicatorID->setMaximumWidth(60);
          grid->addWidget(errorIndicatorID, 0, 1);
          errorAutoAllocate = checkBox(QStringLiteral("Try auto allocation first"), "errorAutoAllocate", annotator.autoAllocateIndicatorID);
          QObject::connect(errorAutoAllocate, &QCheckBox::clicked, this, [this](bool on) { settings.errorAnnotatorSettings.autoAllocateIndicatorID = on; });
          grid->addWidget(errorAutoAllocate, 0, 2, 1, 2);
          errorStyleLabel = new QLabel(QStringLiteral("Indicator Style:"));
          grid->addWidget(errorStyleLabel, 1, 0);
          errorStyle = styleDropdown("errorIndicatorStyle", annotator.indicatorStyle);
          QObject::connect(errorStyle, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) settings.errorAnnotatorSettings.indicatorStyle = i; });
          grid->addWidget(errorStyle, 1, 1);
          errorFgLabel = new QLabel(QStringLiteral("Foreground color:"));
          grid->addWidget(errorFgLabel, 1, 2);
          errorFgColor = new ColorButton(QStringLiteral("errorIndicatorForegroundColor"));
          errorFgColor->setColour(annotator.indicatorForegroundColor);
          errorFgColor->changed = [this](COLORREF c) { settings.errorAnnotatorSettings.indicatorForegroundColor = c; };
          grid->addWidget(errorFgColor, 1, 3);
          grid->setColumnStretch(4, 1);
          indicatorLayout->addLayout(grid);
          layout->addWidget(indicatorGroup);
          layout->addStretch();

          enableGroup(Group::Annotation, annotator.enableAnnotation);
          enableGroup(Group::Indication, annotator.enableIndication);
          return page;
        }

        QWidget* createCompilerTab() {
          auto* page = new QWidget;
          auto* layout = new QVBoxLayout(page);
          const CompilerSettings& compiler = settings.compilerSettings;
          auto* group = new QGroupBox(QStringLiteral("Compiler mode"));
          auto* grid = new QGridLayout(group);
          radioAuto = new QRadioButton(QStringLiteral("Auto"));
          radioAuto->setObjectName(QStringLiteral("radioAuto"));
          radioAuto->setToolTip(QStringLiteral("In this mode, Papyrus compiler to be used is determined by the path of source script file. If it's under a detected game's directory, that game's settings will be used. Otherwise, "
                                               "default game's settings will be used, except for output directory, which will use the one configured for auto mode."));
          grid->addWidget(radioAuto, 0, 0);
          autoDefaultGameLabel = new QLabel(QStringLiteral("Default game:"));
          grid->addWidget(autoDefaultGameLabel, 0, 1);
          autoDefaultGame = new QComboBox;
          autoDefaultGame->setObjectName(QStringLiteral("autoDefaultGame"));
          grid->addWidget(autoDefaultGame, 0, 2);
          autoDefaultOutputLabel = new QLabel(QStringLiteral("Default output directory:"));
          grid->addWidget(autoDefaultOutputLabel, 1, 1);
          autoDefaultOutput = new QLineEdit(q(compiler.autoModeOutputDirectory));
          autoDefaultOutput->setObjectName(QStringLiteral("autoDefaultOutput"));
          grid->addWidget(autoDefaultOutput, 1, 2, 1, 2);

          const char* names[] {"", "Skyrim", "SSE", "FO4"};
          for (int i = std::to_underlying(Game::Auto) + 1; i < static_cast<int>(game::games.size()); ++i) {
            auto game = static_cast<Game>(i);
            GameRow& row = gameRows[game];
            row.radio = new QRadioButton(q(game::gameNames[i].second));
            row.radio->setObjectName(QStringLiteral("radio") + QString::fromLatin1(names[i]));
            row.toggle = new QPushButton;
            row.toggle->setObjectName(QStringLiteral("toggle") + QString::fromLatin1(names[i]));
            row.configure = new QPushButton(QStringLiteral("Configure"));
            row.configure->setObjectName(QStringLiteral("configure") + QString::fromLatin1(names[i]));
            grid->addWidget(row.radio, i + 1, 0);
            grid->addWidget(row.toggle, i + 1, 1);
            grid->addWidget(row.configure, i + 1, 2, Qt::AlignLeft);
            QObject::connect(row.toggle, &QPushButton::clicked, this, [this, game] { toggleGame(game); });
            QObject::connect(row.configure, &QPushButton::clicked, this, [this, game] { configureGame(game); });
            enableGameRow(game, compiler.gameSettings(game).enabled);
          }
          grid->setColumnStretch(3, 1);
          layout->addWidget(group);
          allowUnmanagedSource = checkBox(QStringLiteral("Allow compiling files not recognized as Papyrus script"), "allowUnmanagedSource", compiler.allowUnmanagedSource);
          layout->addWidget(allowUnmanagedSource);
          layout->addStretch();

          QRadioButton* radios[] {radioAuto, gameRows[Game::Skyrim].radio, gameRows[Game::SkyrimSE].radio, gameRows[Game::Fallout4].radio};
          radios[std::to_underlying(compiler.gameMode)]->setChecked(true);
          updateAutoModeDefaultGame();
          if (compiler.autoModeDefaultGame != Game::Auto) {
            const int index = autoDefaultGame->findText(q(game::gameNames[std::to_underlying(compiler.autoModeDefaultGame)].second));
            if (index >= 0) {
              autoDefaultGame->setCurrentIndex(index);
            }
          }
          return page;
        }

        void enableGameRow(Game game, bool enabled) {
          GameRow& row = gameRows[game];
          row.radio->setEnabled(enabled);
          row.configure->setEnabled(enabled);
          row.toggle->setText(enabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
        }

        void addGameTab(Game game) {
          const CompilerSettings::GameSettings& gameSettings = settings.compilerSettings.gameSettings(game);
          GameTab tab;
          tab.page = new QWidget;
          tab.page->setObjectName(QStringLiteral("gameTab") + QString::number(std::to_underlying(game)));
          auto* form = new QFormLayout(tab.page);
          auto line = [&](const std::wstring& value, const char* name) {
            auto* edit = new QLineEdit(q(value));
            edit->setObjectName(QString::fromLatin1(name));
            return edit;
          };
          tab.installPath = line(gameSettings.installPath, "installPath");
          form->addRow(QStringLiteral("Install path:"), tab.installPath);
          tab.compilerPath = line(gameSettings.compilerPath, "compilerPath");
          form->addRow(QStringLiteral("Compiler path:"), tab.compilerPath);
          // Import directories is a semi-colon delimited multi-line text.
          tab.importDirectories = new QPlainTextEdit(q(gameSettings.importDirectories).split(QLatin1Char(';')).join(QLatin1Char('\n')));
          tab.importDirectories->setObjectName(QStringLiteral("importDirectories"));
          tab.importDirectories->setFixedHeight(72);
          form->addRow(QStringLiteral("Import directories:\n(One per line, no\ntrailing slash)"), tab.importDirectories);
          tab.outputDirectory = line(gameSettings.outputDirectory, "outputDirectory");
          form->addRow(QStringLiteral("Output directory:"), tab.outputDirectory);
          tab.flagFile = line(gameSettings.flagFile, "flagFile");
          form->addRow(QStringLiteral("Flag file:"), tab.flagFile);
          tab.anonymize = checkBox(QStringLiteral("Anonymize generated PEX"), "anonymize", gameSettings.anonynmizeFlag);
          form->addRow(tab.anonymize);
          auto* flags = new QHBoxLayout;
          tab.optimize = checkBox(QStringLiteral("Optimize flag"), "optimize", gameSettings.optimizeFlag);
          flags->addWidget(tab.optimize);
          if (game == Game::Fallout4) {
            tab.release = checkBox(QStringLiteral("Release flag"), "release", gameSettings.releaseFlag);
            tab.final = checkBox(QStringLiteral("Final flag"), "final", gameSettings.finalFlag);
            flags->addWidget(tab.release);
            flags->addWidget(tab.final);
          }
          flags->addStretch();
          form->addRow(flags);

          // after the Compiler tab and the tabs of the games before this one
          int index = tabs->indexOf(tabs->widget(3)) + 1;
          for (int i = std::to_underlying(Game::Auto) + 1; i < std::to_underlying(game); ++i) {
            auto it = gameTabs.find(static_cast<Game>(i));
            if (it != gameTabs.end()) {
              index = tabs->indexOf(it->second.page) + 1;
            }
          }
          tabs->insertTab(index, tab.page, q(game::gameNames[std::to_underlying(game)].second));
          gameTabs[game] = tab;
        }

        void removeGameTab(Game game) {
          auto it = gameTabs.find(game);
          if (it != gameTabs.end()) {
            tabs->removeTab(tabs->indexOf(it->second.page));
            delete it->second.page;
            gameTabs.erase(it);
          }
        }

        void toggleGame(Game game) {
          auto& gameSettings = settings.compilerSettings.gameSettings(game);
          if (gameSettings.enabled) {
            removeGameTab(game);
            gameSettings.enabled = false;
          } else {
            gameSettings.enabled = true;
            addGameTab(game);
          }
          enableGameRow(game, gameSettings.enabled);
          updateAutoModeDefaultGame();
        }

        void configureGame(Game game) {
          auto it = gameTabs.find(game);
          if (it != gameTabs.end()) {
            tabs->setCurrentWidget(it->second.page);
          }
        }

        void updateAutoModeDefaultGame() {
          const CompilerSettings& compiler = settings.compilerSettings;
          const bool enabled = compiler.skyrim.enabled || compiler.sse.enabled || compiler.fo4.enabled;
          enableGroup(Group::GameAuto, enabled);
          // Keep current selection
          const QString currentSelection = autoDefaultGame->currentText();
          autoDefaultGame->clear();
          if (enabled) {
            for (int i = static_cast<int>(Game::Auto) + 1; i < static_cast<int>(game::games.size()); ++i) {
              if (compiler.gameSettings(static_cast<Game>(i)).enabled) {
                autoDefaultGame->addItem(q(game::gameNames[i].second));
              }
            }
          } else {
            autoDefaultGame->addItem(q(game::gameNames[std::to_underlying(Game::Auto)].second));
          }
          const int index = currentSelection.isEmpty() ? -1 : autoDefaultGame->findText(currentSelection);
          autoDefaultGame->setCurrentIndex(index >= 0 ? index : 0);
        }

        QCheckBox* keywordBox(int flag) const {
          for (const auto& [box, boxFlag] : keywordBoxes) {
            if (boxFlag == flag) {
              return box;
            }
          }
          return nullptr;
        }

        void updateEnabledKeywords() {
          int keywords = KEYWORD_NONE;
          for (const auto& [box, flag] : keywordBoxes) {
            if (box->isChecked()) {
              keywords |= flag;
            }
          }
          settings.keywordMatcherSettings.enabledKeywords = keywords;
        }

        void enableGroup(Group group, bool enabled) {
          switch (group) {
            case Group::ClassLink:
              for (QWidget* widget : std::initializer_list<QWidget*> {classLinkUnderline, classLinkFgLabel, classLinkFgColor, classLinkBgLabel, classLinkBgColor, classLinkModifierLabel, modifierShift, modifierCtrl, modifierAlt}) {
                widget->setEnabled(enabled);
              }
              break;
            case Group::Hover:
              for (QWidget* widget : std::initializer_list<QWidget*> {hoverProperty, hoverDelayLabel, hoverDelay}) {
                widget->setEnabled(enabled);
              }
              break;
            case Group::Matcher:
              keywordsLabel->setEnabled(enabled);
              for (const auto& [box, flag] : keywordBoxes) {
                box->setEnabled(enabled && (flag != KEYWORD_ELSE || keywordBox(KEYWORD_IF)->isChecked()));
              }
              for (QWidget* widget : std::initializer_list<QWidget*> {matcherIndicatorLabel, matcherIndicatorID, matchedStyleLabel, matchedStyle, matchedFgLabel, matchedFgColor, unmatchedStyleLabel, unmatchedStyle, unmatchedFgLabel, unmatchedFgColor}) {
                widget->setEnabled(enabled);
              }
              break;
            case Group::Annotation:
              for (QWidget* widget : std::initializer_list<QWidget*> {annotationFgLabel, annotationFgColor, annotationBgLabel, annotationBgColor, annotationItalic, annotationBold}) {
                widget->setEnabled(enabled);
              }
              break;
            case Group::Indication:
              for (QWidget* widget : std::initializer_list<QWidget*> {errorIndicatorLabel, errorIndicatorID, errorStyleLabel, errorStyle, errorFgLabel, errorFgColor}) {
                widget->setEnabled(enabled);
              }
              break;
            case Group::GameAuto:
              for (QWidget* widget : std::initializer_list<QWidget*> {radioAuto, autoDefaultGameLabel, autoDefaultGame, autoDefaultOutputLabel, autoDefaultOutput}) {
                widget->setEnabled(enabled);
              }
              break;
          }
        }

        void invalidSetting(const QString& text) { messageBox(this, text, QStringLiteral("Invalid setting"), QMessageBox::Critical); }

        bool saveSettings() {
          const std::wstring hoverDelayStr = w(hoverDelay->text());
          if (!utility::isNumber(hoverDelayStr) || std::stoi(hoverDelayStr) <= 0) {
            invalidSetting(QStringLiteral("Hover delay needs to be a positive number (in millisecond)"));
            return false;
          }
          const std::wstring matcherIndicatorIDStr = w(matcherIndicatorID->text());
          if (!utility::isNumber(matcherIndicatorIDStr) || std::stoi(matcherIndicatorIDStr) < 9 || std::stoi(matcherIndicatorIDStr) > 20) {
            invalidSetting(QStringLiteral("Indicator ID needs to be a number between 9 and 20"));
            return false;
          }
          const std::wstring errorIndicatorIDStr = w(errorIndicatorID->text());
          if (!utility::isNumber(errorIndicatorIDStr) || std::stoi(errorIndicatorIDStr) < 9 || std::stoi(errorIndicatorIDStr) > 20) {
            invalidSetting(QStringLiteral("Indicator ID needs to be a number between 9 and 20"));
            return false;
          }

          LexerSettings& lexer = settings.lexerSettings;
          lexer.enableClassNameCache = classNameCaching->isChecked();
          lexer.classLinkClickModifier = SCMOD_NORM | (modifierShift->isChecked() ? SCMOD_SHIFT : SCMOD_NORM) | (modifierCtrl->isChecked() ? SCMOD_CTRL : SCMOD_NORM) | (modifierAlt->isChecked() ? SCMOD_ALT : SCMOD_NORM);
          lexer.enableHover = hover->isChecked();
          lexer.enabledHoverCategories = hoverProperty->isChecked() ? HOVER_CATEGORY_PROPERTY : HOVER_CATEGORY_NONE;
          lexer.hoverDelay = std::stoi(hoverDelayStr);
          settings.keywordMatcherSettings.defaultIndicatorID = std::stoi(matcherIndicatorIDStr);
          settings.errorAnnotatorSettings.defaultIndicatorID = std::stoi(errorIndicatorIDStr);

          CompilerSettings& compiler = settings.compilerSettings;
          compiler.gameMode = gameRows[Game::Skyrim].radio->isChecked() ? Game::Skyrim
            : gameRows[Game::SkyrimSE].radio->isChecked() ? Game::SkyrimSE
            : gameRows[Game::Fallout4].radio->isChecked() ? Game::Fallout4
            : Game::Auto;
          compiler.allowUnmanagedSource = allowUnmanagedSource->isChecked();
          compiler.autoModeOutputDirectory = w(autoDefaultOutput->text());
          compiler.autoModeDefaultGame = game::games[w(autoDefaultGame->currentText())];
          for (auto& [game, tab] : gameTabs) {
            CompilerSettings::GameSettings& gameSettings = compiler.gameSettings(game);
            gameSettings.installPath = w(tab.installPath->text());
            gameSettings.compilerPath = w(tab.compilerPath->text());
            gameSettings.outputDirectory = w(tab.outputDirectory->text());
            gameSettings.flagFile = w(tab.flagFile->text());
            gameSettings.anonynmizeFlag = tab.anonymize->isChecked();
            gameSettings.optimizeFlag = tab.optimize->isChecked();
            if (game == Game::Fallout4) {
              gameSettings.releaseFlag = tab.release->isChecked();
              gameSettings.finalFlag = tab.final->isChecked();
            }
            QStringList directories = tab.importDirectories->toPlainText().split(QLatin1Char('\n'));
            while (!directories.isEmpty() && directories.back().isEmpty()) {
              directories.removeLast(); // Trim trailing semicolons.
            }
            gameSettings.importDirectories = w(directories.join(QLatin1Char(';')));
          }

          if (settingsUpdatedFunc) {
            settingsUpdatedFunc();
          }
          return true;
        }

        Settings& settings;
        std::function<void()> settingsUpdatedFunc;
        QTabWidget* tabs {};
        // Lexer
        QCheckBox* foldMiddle {};
        QCheckBox* classNameCaching {};
        QCheckBox* classLink {};
        QCheckBox* classLinkUnderline {};
        QLabel* classLinkFgLabel {};
        ColorButton* classLinkFgColor {};
        QLabel* classLinkBgLabel {};
        ColorButton* classLinkBgColor {};
        QLabel* classLinkModifierLabel {};
        QCheckBox* modifierShift {};
        QCheckBox* modifierCtrl {};
        QCheckBox* modifierAlt {};
        QCheckBox* hover {};
        QCheckBox* hoverProperty {};
        QLabel* hoverDelayLabel {};
        QLineEdit* hoverDelay {};
        // Keyword matcher
        QCheckBox* matcher {};
        QLabel* keywordsLabel {};
        std::vector<std::pair<QCheckBox*, int>> keywordBoxes;
        QLabel* matcherIndicatorLabel {};
        QLineEdit* matcherIndicatorID {};
        QCheckBox* matcherAutoAllocate {};
        QLabel* matchedStyleLabel {};
        QComboBox* matchedStyle {};
        QLabel* matchedFgLabel {};
        ColorButton* matchedFgColor {};
        QLabel* unmatchedStyleLabel {};
        QComboBox* unmatchedStyle {};
        QLabel* unmatchedFgLabel {};
        ColorButton* unmatchedFgColor {};
        // Error annotator
        QCheckBox* enableAnnotation {};
        QLabel* annotationFgLabel {};
        ColorButton* annotationFgColor {};
        QLabel* annotationBgLabel {};
        ColorButton* annotationBgColor {};
        QCheckBox* annotationItalic {};
        QCheckBox* annotationBold {};
        QCheckBox* enableIndication {};
        QLabel* errorIndicatorLabel {};
        QLineEdit* errorIndicatorID {};
        QCheckBox* errorAutoAllocate {};
        QLabel* errorStyleLabel {};
        QComboBox* errorStyle {};
        QLabel* errorFgLabel {};
        ColorButton* errorFgColor {};
        // Compiler
        QRadioButton* radioAuto {};
        QLabel* autoDefaultGameLabel {};
        QComboBox* autoDefaultGame {};
        QLabel* autoDefaultOutputLabel {};
        QLineEdit* autoDefaultOutput {};
        std::map<Game, GameRow> gameRows;
        QCheckBox* allowUnmanagedSource {};
        std::map<Game, GameTab> gameTabs;
    };

    // ---- AboutDialog.cpp (IDD_ABOUT_DIALOG)
    void showAboutDialog() {
    	nplx::showAbout(NPLX_PORT_INFO, "Papyrus script (Skyrim, Fallout 4) lexer and compiler.\nCopyright 2021. License: GNU General Public Licence v3.\nAuthors: Tschilkroete (original), blu3mania.\nThis plugin includes source code (original/modified) from the following libraries: Notepad++, Scintilla/Lexilla (https://www.scintilla.org), Guidelines Support Library (https://github.com/microsoft/GSL).", mainWindow());
    }

    // ---- Plugin.cpp
    class Plugin {
      public:
        enum class Menu { Compile, GoToMatch, Options, Seperator1, Advanced, Seperator2, About, COUNT };

        FuncItem funcs[std::to_underlying(Menu::COUNT)] {};

        void setNppData(const NppData& data) {
          host().setInfo(data);
          initializeComponents();
        }

        void onNotification(SCNotification* notification) {
          const NppData& nppData = host().data();
          if ((notification->nmhdr.hwndFrom == nppData._scintillaMainHandle) || (notification->nmhdr.hwndFrom == nppData._scintillaSecondHandle)) {
            switch (notification->nmhdr.code) {
              case SCN_HOTSPOTCLICK:
              case SCN_HOTSPOTDOUBLECLICK:
                handleHotspotClick(notification);
                break;
              case SCN_DWELLSTART:
                handleMouseHover(notification, true);
                break;
              case SCN_DWELLEND:
                handleMouseHover(notification, false);
                break;
              case SCN_MODIFIED:
                if (notification->modificationType & SC_MOD_INSERTTEXT || notification->modificationType & SC_MOD_DELETETEXT) {
                  handleContentChange(notification);
                }
                break;
              case SCN_UPDATEUI:
                if (notification->updated & SC_UPDATE_SELECTION) {
                  handleSelectionChange(notification);
                }
                break;
            }
          } else if (notification->nmhdr.hwndFrom == nppData._nppHandle) {
            switch (notification->nmhdr.code) {
              case NPPN_READY:
                // NPLX: SCN_MODIFIED reaches plugins only for the flags they ask for
                host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT);
                setupAdvancedMenu();
                break;
              case NPPN_BEFORESHUTDOWN:
                isShuttingDown = true;
                break;
              case NPPN_CANCELSHUTDOWN:
                isShuttingDown = false;
                break;
              case NPPN_EXTERNALLEXERBUFFER:
                Lexer::assignBufferID(static_cast<npp_buffer_t>(notification->nmhdr.idFrom));
                break;
              case NPPN_BUFFERACTIVATED:
                if (!isShuttingDown) {
                  handleBufferActivation(static_cast<npp_buffer_t>(notification->nmhdr.idFrom), false);
                }
                break;
              case NPPN_LANGCHANGED:
                handleBufferActivation(static_cast<npp_buffer_t>(notification->nmhdr.idFrom), true);
                break;
              case NPPN_DARKMODECHANGED:
                updateNppUIParameters();
                break;
            }
          }
        }

        void compile();
        void goToMatch() {
          if (keywordMatcher) {
            keywordMatcher->goToMatchedPos();
          }
        }
        void showSettings();
        void showAbout() { showAboutDialog(); }

      private:
        void initializeComponents();
        void copyLexerConfigFile(bool isStartupCheck = false);
        void updateNppUIParameters();
        void handleBufferActivation(npp_buffer_t bufferID, bool fromLangChange);
        void handleHotspotClick(SCNotification* notification);
        void handleMouseHover(SCNotification* notification, bool hovering);
        void handleContentChange(SCNotification* notification);
        void handleSelectionChange(SCNotification* notification);
        void onSettingsUpdated();
        void updateLexerDataGameSettings(Game game, const CompilerSettings::GameSettings& gameSettings);
        void detectLangID();
        bool isCurrentBufferManaged(HWND scintillaHandle);
        npp_buffer_t getBufferFromScintillaHandle(HWND scintillaHandle) const;
        std::pair<Game, bool> detectGameType(const std::wstring& filePath, const CompilerSettings& compilerSettings) const;
        void clearActiveCompilation();
        void setGoToMatchEnabled(bool enabled);
        QAction* commandAction(Menu item) const;
        bool copyFile(const QString& sourceFile, const QString& destinationFile, QWidget* ownerWindow);

        // the compiler (upstream Compiler.cpp)
        void startCompiler(const CompilationRequest& request);
        void onCompilerFinished(const CompilationRequest& request, const std::wstring& outputDirectory, const std::vector<std::string>& scriptNameComponents);
        void parseErrors(const std::wstring& errorText, const CompilerSettings::GameSettings& gameSettings, const std::wstring& outputDirectory);
        bool anonymizeOutput(const std::wstring& outputFile, std::wstring& errorMsg);
        void anonymizeCurrentField(std::fstream& file, bool isBigEndian);
        int readSize(std::fstream& file, bool isBigEndian);

        // upstream's PPM_* messages
        void onCompilationDone(bool anonymized);
        void onCompilationFailed(const std::vector<Error>* errors, bool hasUnparsableLines);
        void onCompilerNotFound();
        void onAnonymizationFailed(const std::wstring& message);
        void onOtherError(const std::wstring& message, const std::wstring& title);
        void jumpToError(const Error& error);

        // Advanced menu
        void setupAdvancedMenu();
        void resetLexerStyles() { copyLexerConfigFile(); }
        void showLangID();
        void installAutoCompletion();
        void installFunctionList();

        UIParameters uiParameters {};
        Settings settings;
        SettingsStorage settingsStorage;
        bool compilerReady {false};
        QPointer<QProcess> compilerProcess;
        CompilationRequest activeCompilationRequest;
        bool isCompilingCurrentFile {false};
        QPointer<ErrorsWindow> errorsWindow;
        std::unique_ptr<ErrorAnnotator> errorAnnotator;
        std::unique_ptr<KeywordMatcher> keywordMatcher;
        std::list<Error> activatedErrorsTrackingList;
        int jumpToErrorLineGeneration {0};
        npp_lang_type_t scriptLangID {0};
        bool isShuttingDown {false};
    };

    Plugin papyrusPlugin;

    void Plugin::initializeComponents() {
      const NppData& nppData = host().data();
      lexerData = std::make_unique<LexerData>(nppData, settings.lexerSettings);
      errorsWindow = new ErrorsWindow;
      errorsWindow->jumpToError = [this](const Error& error) { jumpToError(error); };
      errorAnnotator = std::make_unique<ErrorAnnotator>(nppData, settings.errorAnnotatorSettings);
      keywordMatcher = std::make_unique<KeywordMatcher>(nppData, settings.keywordMatcherSettings);

      const QString config = configPath();
      if (!config.isEmpty()) {
        QDir().mkpath(config);
        utility::logger.init(w(config + QStringLiteral("/Papyrus.log")));
        updateNppUIParameters();
        copyLexerConfigFile(true);

        // Load settings
        settingsStorage.init(w(config + QStringLiteral("/Papyrus.ini")));
        settings.loadSettings(settingsStorage, utility::Version(PLUGIN_VERSION));
        onSettingsUpdated();

        // Only initialize compiler when settings are ready.
        compilerReady = true;
      }
    }

    void Plugin::copyLexerConfigFile(bool isStartupCheck) {
      QWidget* ownerWindow = isStartupCheck ? nullptr : mainWindow();
      const bool dark = NppDarkMode::isEnabled();
      if (!isStartupCheck) {
        QMessageBox box(QMessageBox::Question, q(PLUGIN_NAME L" plugin"),
          QStringLiteral("Do you really want to reset Lexer styles to %1 mode default?").arg(dark ? QStringLiteral("dark") : QStringLiteral("light")),
          QMessageBox::Yes | QMessageBox::No, mainWindow());
        box.setObjectName(QStringLiteral("PapyrusQuestion"));
        if (box.exec() != QMessageBox::Yes) {
          return;
        }
      }

      const QString lexerConfigFile = configPath() + QStringLiteral("/Papyrus.xml");
      if (!isStartupCheck || !QFileInfo::exists(lexerConfigFile)) {
        // Copy default Lexer configuration file from the one installed with the plugin.
        const QString currentThemeConfigFile = dark ? pluginDir() + QStringLiteral("/themes/DarkModeDefault/Papyrus.xml") : pluginDir() + QStringLiteral("/Papyrus.xml");
        if (!copyFile(currentThemeConfigFile, lexerConfigFile, ownerWindow)) {
          QString msg;
          if (isStartupCheck) {
            // Can't generate lexer configuration file. Mark lexer as unusable.
            lexerData->usable = false;
            msg = QStringLiteral("Papyrus.xml is missing and cannot be automatically generated.\n\n");
          } else {
            msg = QStringLiteral("Papyrus.xml cannot be copied.\n\n");
          }
          msg += QStringLiteral("\nPlease manually copy the file ") + currentThemeConfigFile + QStringLiteral("\n");
          msg += QStringLiteral("to ") + configPath() + QStringLiteral(".\n");
          msg += QStringLiteral("Then, relaunch NotePadLX for it to take effect.");
          if (isStartupCheck) {
            // NPLX: setInfo runs before the main window is shown; the box waits for the event loop
            nplx::post([msg] { pluginMessage(msg, QMessageBox::Critical); });
          } else {
            pluginMessage(msg, QMessageBox::Critical);
          }
        } else if (!isStartupCheck) {
          pluginMessage(QStringLiteral("Successfully copied Papyrus.xml. Please relaunch NotePadLX for it to take effect."));
        }
      }
    }

    void Plugin::updateNppUIParameters() {
      const bool darkModeEnabled = NppDarkMode::isEnabled();
      if (uiParameters.darkModeEnabled != darkModeEnabled) {
        uiParameters.darkModeEnabled = darkModeEnabled;
        // Reload themed settings only if settings is already loaded
        if (settings.loaded) {
          settings.loadThemedSettings(settingsStorage);
        }
      }
    }

    void Plugin::handleBufferActivation(npp_buffer_t bufferID, bool fromLangChange) {
      const NppData& nppData = host().data();
      // Make sure Papyrus script langID is detected.
      detectLangID();

      npp_view_t currentView = static_cast<npp_view_t>(host().npp(NPPM_GETCURRENTVIEW));
      std::wstring filePath = utility::getFilePathFromBuffer(nppData._nppHandle, bufferID);
      if (!filePath.empty()) {
        // Set detected game for lexer.
        auto [detectedGame, useAutoModeOutputDirectory] = detectGameType(filePath, settings.compilerSettings);
        if (lexerData && !fromLangChange) {
          lexerData->currentGame = detectedGame;
        }

        // Check if active compilation file is still the current one on either view.
        if (activeCompilationRequest.bufferID != 0) {
          isCompilingCurrentFile = utility::compare(activeCompilationRequest.filePath, filePath);
          if (isCompilingCurrentFile && !fromLangChange) {
            setStatus(L"Compiling...");
          }
        }

        // Check if we are waiting for a file to open as a result of user selecting an error from list.
        HWND scintillaHandle = (currentView == MAIN_VIEW) ? nppData._scintillaMainHandle : nppData._scintillaSecondHandle;
        if (!activatedErrorsTrackingList.empty() && !fromLangChange) {
          // Check if activated file is in the tracking list.
          auto iter = std::remove_if(activatedErrorsTrackingList.begin(), activatedErrorsTrackingList.end(),
            [&](const auto& error) { return utility::compare(error.file, filePath); });
          if (iter != activatedErrorsTrackingList.end()) {
            // Scintilla's line number is zero-based.
            const int line = iter->line - 1;
            // When the buffer is big, asking Scintilla to scroll immediately doesn't always work, so use a short timer.
            const int generation = ++jumpToErrorLineGeneration;
            QTimer::singleShot(100, mainWindow(), [this, generation, bufferID, scintillaHandle, line] {
              // Make sure the active document is still the one we are tracking before scrolling.
              if (generation == jumpToErrorLineGeneration && bufferID == static_cast<npp_buffer_t>(host().npp(NPPM_GETCURRENTBUFFERID))) {
                ::SendMessage(scintillaHandle, SCI_GOTOLINE, line, 0);
              }
            });
            // Get rid of all tracked errors in the list for the same file.
            activatedErrorsTrackingList.erase(iter, activatedErrorsTrackingList.end());
          }
        }

        bool isManagedBuffer = false;
        const bool isPapyrusScriptFile = utility::endsWith(filePath, L".psc");
        npp_lang_type_t currentFileLangID {};
        host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&currentFileLangID));

        bool keywordMatched = false;
        if (currentFileLangID == scriptLangID) {
          // Papyrus script file lexed by this plugin's lexer, need to check/update annotation.
          isManagedBuffer = true;
          // If not compiling current file, check its game type and update status message (if applicable).
          if (!isCompilingCurrentFile && detectedGame != Game::Auto) {
            setStatus(L"[" + game::gameNames[std::to_underlying(detectedGame)].second + L"] " + Lexer::statusText());
          }
          if (keywordMatcher) {
            keywordMatched = keywordMatcher->match(scintillaHandle);
          }
        } else if (isPapyrusScriptFile && fromLangChange && keywordMatcher) {
          // Papyrus script file changed to other language, clear keyword matching.
          keywordMatcher->clear();
        }
        setGoToMatchEnabled(keywordMatched);

        // Only Papyrus script and assembly files can be annotated.
        if ((isPapyrusScriptFile || utility::endsWith(filePath, L".pas")) && !fromLangChange && errorAnnotator) {
          errorAnnotator->annotate(currentView, filePath);
        }

        if (lexerData) {
          BufferActivationEventData bufferActivationEventData {
            .view = currentView,
            .bufferID = bufferID,
            .isManagedBuffer = isManagedBuffer
          };
          lexerData->bufferActivated = bufferActivationEventData;
        }
      }
    }

    void Plugin::handleHotspotClick(SCNotification* notification) {
      // Only handle hotspot click if it's from a document buffer shown on current view and is managed by this plugin's lexer, and key modifier/mouse click match configuration.
      if (lexerData
        && (notification->nmhdr.code == SCN_HOTSPOTDOUBLECLICK) == lexerData->settings.classLinkRequiresDoubleClick
        && notification->modifiers == lexerData->settings.classLinkClickModifier
        && isCurrentBufferManaged(static_cast<HWND>(notification->nmhdr.hwndFrom))) {
        HWND scintillaHandle = static_cast<HWND>(notification->nmhdr.hwndFrom);
        ClickEventData clickEventData {
          .scintillaHandle = scintillaHandle,
          .bufferID = getBufferFromScintillaHandle(scintillaHandle),
          .position = notification->position
        };
        lexerData->clickEventData = clickEventData;
      }
    }

    void Plugin::handleMouseHover(SCNotification* notification, bool hovering) {
      if (lexerData) {
        HWND scintillaHandle = static_cast<HWND>(notification->nmhdr.hwndFrom);
        HoverEventData hoverEventData {
          .scintillaHandle = scintillaHandle,
          .bufferID = getBufferFromScintillaHandle(scintillaHandle),
          .hovering = hovering,
          .position = notification->position
        };
        lexerData->hoverEventData = hoverEventData;
      }
    }

    void Plugin::handleContentChange(SCNotification* notification) {
      if (lexerData) {
        HWND scintillaHandle = static_cast<HWND>(notification->nmhdr.hwndFrom);
        ChangeEventData changeEventData {
          .scintillaHandle = scintillaHandle,
          .bufferID = getBufferFromScintillaHandle(scintillaHandle),
          .position = notification->position,
          .linesAdded = notification->linesAdded
        };
        lexerData->changeEventData = changeEventData;
      }
    }

    void Plugin::handleSelectionChange(SCNotification* notification) {
      bool keywordMatched = false;
      if (isCurrentBufferManaged(static_cast<HWND>(notification->nmhdr.hwndFrom)) && keywordMatcher) {
        keywordMatched = keywordMatcher->match(static_cast<HWND>(notification->nmhdr.hwndFrom));
      }
      setGoToMatchEnabled(keywordMatched);
    }

    void Plugin::onSettingsUpdated() {
      if (lexerData) {
        updateLexerDataGameSettings(Game::Skyrim, settings.compilerSettings.skyrim);
        updateLexerDataGameSettings(Game::SkyrimSE, settings.compilerSettings.sse);
        updateLexerDataGameSettings(Game::Fallout4, settings.compilerSettings.fo4);
      }
    }

    void Plugin::updateLexerDataGameSettings(Game game, const CompilerSettings::GameSettings& gameSettings) {
      if (lexerData) {
        lexerData->importDirectories[game].clear();
        std::wstringstream stream(gameSettings.importDirectories);
        std::wstring path;
        while (std::getline(stream, path, L';')) {
          lexerData->importDirectories[game].push_back(path);
        }
      }
    }

    void Plugin::detectLangID() {
      if (scriptLangID == 0) {
        auto isLexer = [](int langID) {
          char name[64] {};
          host().npp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(langID), reinterpret_cast<LPARAM>(name));
          return std::strcmp(name, LEXER_NAME) == 0;
        };
        for (npp_lang_type_t i = L_EXTERNAL; i < L_EXTERNAL + NB_MAX_EXTERNAL_LANG; ++i) {
          if (isLexer(i)) {
            scriptLangID = i;
            break;
          }
        }
        if (scriptLangID != 0 && lexerData) {
          // Update lexer's data as it needs to know if current file is lexed by it.
          lexerData->scriptLangID = scriptLangID;
        }
      }
    }

    bool Plugin::isCurrentBufferManaged(HWND scintillaHandle) {
      const NppData& nppData = host().data();
      npp_view_t currentView = static_cast<npp_view_t>(host().npp(NPPM_GETCURRENTVIEW));
      if ((currentView == MAIN_VIEW && scintillaHandle != nppData._scintillaMainHandle) || (currentView == SUB_VIEW && scintillaHandle != nppData._scintillaSecondHandle)) {
        return false;
      }
      detectLangID();
      npp_lang_type_t currentFileLangID {};
      host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&currentFileLangID));
      return (currentFileLangID == scriptLangID);
    }

    npp_buffer_t Plugin::getBufferFromScintillaHandle(HWND scintillaHandle) const {
      const NppData& nppData = host().data();
      return utility::getActiveBufferIdOnView(nppData._nppHandle, scintillaHandle == nppData._scintillaMainHandle ? MAIN_VIEW : SUB_VIEW);
    }

    std::pair<Game, bool> Plugin::detectGameType(const std::wstring& filePath, const CompilerSettings& compilerSettings) const {
      Game detectedGameType = compilerSettings.gameMode;
      bool useAutoModeOutputDirectory = false;
      if (detectedGameType == Game::Auto) {
        for (int i = std::to_underlying(Game::Auto) + 1; i < static_cast<int>(game::games.size()); ++i) {
          auto game = static_cast<Game>(i);
          const CompilerSettings::GameSettings& gameSettings = compilerSettings.gameSettings(game);
          if (gameSettings.enabled && !gameSettings.installPath.empty() && utility::startsWith(filePath, gameSettings.installPath)) {
            detectedGameType = game;
            break;
          }
        }
        if (detectedGameType == Game::Auto) {
          // Can't detect, use auto mode default game instead.
          detectedGameType = compilerSettings.autoModeDefaultGame;
          useAutoModeOutputDirectory = true;
        }
      }
      return std::make_pair(detectedGameType, useAutoModeOutputDirectory);
    }

    void Plugin::clearActiveCompilation() {
      activeCompilationRequest = CompilationRequest {};
      isCompilingCurrentFile = false;
    }

    QAction* Plugin::commandAction(Menu item) const {
      const int cmdID = funcs[std::to_underlying(item)]._cmdID;
      auto* menu = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU));
      if (!menu || cmdID == 0) {
        return nullptr;
      }
      for (QAction* action : menu->findChildren<QAction*>()) {
        if (action->data().toInt() == cmdID) {
          return action;
        }
      }
      return nullptr;
    }

    void Plugin::setGoToMatchEnabled(bool enabled) {
      if (QAction* action = commandAction(Menu::GoToMatch)) {
        action->setEnabled(enabled);
      }
    }

    void Plugin::onCompilationDone(bool anonymized) {
      if (errorsWindow) {
        errorsWindow->clear();
        errorsWindow->hide();
      }
      std::wstring msg(L"Compilation ");
      if (anonymized) {
        msg += L"and anonymization ";
      }
      msg += L"succeeded";
      if (!isCompilingCurrentFile) {
        msg += L": " + activeCompilationRequest.filePath;
      }
      setStatus(msg);
      clearActiveCompilation();
    }

    void Plugin::onCompilationFailed(const std::vector<Error>* errors, bool hasUnparsableLines) {
      if (errorsWindow) {
        errorsWindow->clear();
        if (errors) {
          errorsWindow->show(*errors);
          if (errorAnnotator) {
            errorAnnotator->annotate(*errors);
          }
        }
      }
      std::wstring msg(L"Compilation failed");
      if (!isCompilingCurrentFile) {
        msg += L": " + activeCompilationRequest.filePath;
      }
      setStatus(msg);
      clearActiveCompilation();
      if (hasUnparsableLines) {
        pluginMessage(QStringLiteral("There are unparsable compilation errors."), QMessageBox::Critical);
      }
    }

    void Plugin::onCompilerNotFound() {
      clearActiveCompilation();
      pluginMessage(QStringLiteral("Can't find the compiler executable"), QMessageBox::Critical);
    }

    void Plugin::onAnonymizationFailed(const std::wstring& message) {
      if (errorsWindow) {
        errorsWindow->clear();
      }
      std::wstring msg(L"Compilation succeeded but anonymization failed: ");
      msg += message;
      if (!isCompilingCurrentFile) {
        msg += L" File: " + activeCompilationRequest.filePath;
      }
      setStatus(msg);
      clearActiveCompilation();
    }

    void Plugin::onOtherError(const std::wstring& message, const std::wstring& title) {
      clearActiveCompilation();
      messageBox(nullptr, q(message), q(title), QMessageBox::Critical);
    }

    void Plugin::jumpToError(const Error& error) {
      if (!error.file.empty()) {
        // Error message with file name. Check if the file is already being actively tracked.
        auto iter = std::find_if(activatedErrorsTrackingList.begin(), activatedErrorsTrackingList.end(),
          [&](const auto& comparisionError) { return comparisionError.file == error.file && comparisionError.line == error.line; });
        if (iter == activatedErrorsTrackingList.end()) {
          // The most recent error selection always takes priority so push it to the front of the queue.
          activatedErrorsTrackingList.push_front(error);
          const std::string path = nplx::narrow(error.file);
          host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
          // NPLX: no buffer activation follows when the file is already the current document
          const npp_buffer_t current = static_cast<npp_buffer_t>(host().npp(NPPM_GETCURRENTBUFFERID));
          if (utility::compare(utility::getFilePathFromBuffer(host().data()._nppHandle, current), error.file)) {
            handleBufferActivation(current, false);
          }
        }
      } else {
        // Generic error message that is not file specific. Show it in a message box.
        messageBox(nullptr, q(error.message), q(PLUGIN_NAME L" compilation error message"), QMessageBox::NoIcon);
      }
    }

    bool Plugin::copyFile(const QString& sourceFile, const QString& destinationFile, QWidget* ownerWindow) {
      auto error = [ownerWindow](const QString& text) {
        if (ownerWindow) {
          pluginMessage(text, QMessageBox::Critical);
        } else {
          nplx::post([text] { pluginMessage(text, QMessageBox::Critical); });
        }
        return false;
      };
      if (!QFileInfo(sourceFile).isFile()) {
        return error(QStringLiteral("Cannot find ") + sourceFile + QStringLiteral(". Please make sure the full package is extracted in plugin folder."));
      }
      QFile source(sourceFile);
      if (!source.open(QIODevice::ReadOnly)) {
        return error(QStringLiteral("Cannot read ") + sourceFile + QStringLiteral(". Please check permission."));
      }
      const QByteArray content = source.readAll();
      QDir().mkpath(QFileInfo(destinationFile).absolutePath());
      QFile destination(destinationFile);
      if (!destination.open(QIODevice::WriteOnly | QIODevice::Truncate) || destination.write(content) != content.size()) {
        // NPLX: no privilege elevation (upstream ran COPY with UAC)
        return error(QStringLiteral("Fail to copy to ") + destinationFile + QStringLiteral(". Please manually copy ") + sourceFile + QStringLiteral(" to it."));
      }
      return true;
    }

    void Plugin::setupAdvancedMenu() {
      QAction* advanced = commandAction(Menu::Advanced);
      if (!advanced || advanced->menu()) {
        return;
      }
      auto* menu = new QMenu(advanced->text(), mainWindow());
      menu->setObjectName(QStringLiteral("PapyrusAdvancedMenu"));
      menu->addAction(QStringLiteral("Reset Lexer styles to current UI theme default..."), [this] { resetLexerStyles(); });
      menu->addAction(QStringLiteral("Show langID..."), [this] { showLangID(); });
      menu->addAction(QStringLiteral("Install auto completion support..."), [this] { installAutoCompletion(); });
      menu->addAction(QStringLiteral("Install function list support..."), [this] { installFunctionList(); });
      advanced->setMenu(menu);
    }

    void Plugin::showLangID() {
      detectLangID();
      if (scriptLangID > 0) {
        pluginMessage(QStringLiteral("Assigned lexer langIDs are listed below\n\nPapyrus Script: %1").arg(scriptLangID));
      } else {
        pluginMessage(QStringLiteral("Cannot determine assigned langID!"), QMessageBox::Warning);
      }
    }

    void Plugin::installAutoCompletion() {
      // NPLX: NotePadLX reads autoCompletion/ from its data folder (NPLX_DATA_DIR, <exe>/data or <exe>/../share/notepadlx)
      char exePath[4096] {};
      host().npp(NPPM_GETNPPDIRECTORY_UTF8, sizeof(exePath), reinterpret_cast<LPARAM>(exePath));
      QStringList candidates;
      if (!qEnvironmentVariable("NPLX_DATA_DIR").isEmpty()) {
        candidates << qEnvironmentVariable("NPLX_DATA_DIR");
      }
      const QString exeDir = QString::fromUtf8(exePath);
      candidates << exeDir + QStringLiteral("/data") << exeDir + QStringLiteral("/../share/notepadlx");
      QString dataDir;
      for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate + QStringLiteral("/langs.model.xml"))) {
          dataDir = QDir(candidate).absolutePath();
          break;
        }
      }
      if (dataDir.isEmpty()) {
        pluginMessage(QStringLiteral("Cannot find the NotePadLX data folder (the one with langs.model.xml)."), QMessageBox::Critical);
        return;
      }
      const QString fileName = QString::fromLatin1(Lexer::name()) + QStringLiteral(".xml");
      if (copyFile(pluginDir() + QStringLiteral("/extras/autoCompletion/") + fileName, dataDir + QStringLiteral("/autoCompletion/") + fileName, mainWindow())) {
        pluginMessage(QStringLiteral("Successfully copied auto completion config file. Please relaunch NotePadLX for it to take effect."));
      }
    }

    void Plugin::installFunctionList() {
      detectLangID();
      char settingsDir[4096] {};
      host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, sizeof(settingsDir), reinterpret_cast<LPARAM>(settingsDir));
      char exePath[4096] {};
      host().npp(NPPM_GETNPPDIRECTORY_UTF8, sizeof(exePath), reinterpret_cast<LPARAM>(exePath));
      const QString destinationDirectory = QString::fromUtf8(settingsDir) + QStringLiteral("/functionList");
      const QString fileName = QString::fromLatin1(Lexer::name()) + QStringLiteral(".xml");
      if (!copyFile(pluginDir() + QStringLiteral("/extras/functionList/") + fileName, destinationDirectory + QLatin1Char('/') + fileName, mainWindow())) {
        return;
      }

      const QString overrideMapFileName = destinationDirectory + QStringLiteral("/overrideMap.xml");
      if (!QFileInfo::exists(overrideMapFileName)) {
        // NPLX: the installed overrideMap.xml (Notepad++ copies it to the user folder on its first start)
        char dataDir[4096] {};
        host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, sizeof(dataDir), reinterpret_cast<LPARAM>(dataDir));
        for (const QString& candidate : {qEnvironmentVariable("NPLX_DATA_DIR"), QString::fromUtf8(exePath) + QStringLiteral("/data"), QString::fromUtf8(exePath) + QStringLiteral("/../share/notepadlx")}) {
          const QString installed = candidate + QStringLiteral("/functionList/overrideMap.xml");
          if (!candidate.isEmpty() && QFileInfo::exists(installed)) {
            QFile::copy(installed, overrideMapFileName);
            break;
          }
        }
      }

      QFile overrideMap(overrideMapFileName);
      QDomDocument xmlDoc;
      if (overrideMap.open(QIODevice::ReadOnly) && xmlDoc.setContent(&overrideMap)) {
        overrideMap.close();
        const QString papyrusScriptAssociationId = fileName;
        QDomElement associationMap = xmlDoc.firstChildElement(QStringLiteral("NotepadPlus")).firstChildElement(QStringLiteral("functionList")).firstChildElement(QStringLiteral("associationMap"));
        QDomElement association = associationMap.firstChildElement(QStringLiteral("association"));
        bool found = false;
        while (!association.isNull()) {
          if (utility::compare(w(papyrusScriptAssociationId), w(association.attribute(QStringLiteral("id"))))) {
            found = true;
            break;
          }
          association = association.nextSiblingElement(QStringLiteral("association"));
        }
        bool needUpdate = false;
        if (found) {
          bool ok = false;
          const int langID = association.attribute(QStringLiteral("langID")).toInt(&ok);
          needUpdate = (!ok || langID != scriptLangID);
        } else if (!associationMap.isNull()) {
          // Create a new association element for Papyrus script language, as the first child.
          association = xmlDoc.createElement(QStringLiteral("association"));
          association.setAttribute(QStringLiteral("id"), papyrusScriptAssociationId);
          associationMap.insertBefore(association, associationMap.firstChildElement(QStringLiteral("association")));
          needUpdate = true;
        }
        if (needUpdate) {
          association.setAttribute(QStringLiteral("langID"), scriptLangID);
          if (overrideMap.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            overrideMap.write(xmlDoc.toByteArray(4));
          }
        }
      }
      pluginMessage(QStringLiteral("Successfully copied function list config file. Please relaunch NotePadLX for it to take effect."));
    }

    void Plugin::compile() {
      if (!compilerReady) {
        setStatus(L"Waiting for completing Papyrus settings...");
        return;
      }
      if (activeCompilationRequest.bufferID == 0) {
        // Check if current file is handled by Papyrus Script lexer.
        const std::wstring currentFile = nplx::widen(host().currentPath());
        detectLangID();
        npp_lang_type_t currentFileLangID {};
        host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&currentFileLangID));

        // Check file extension to make sure it is ".psc", and is lexed by this plugin's lexer or compiling unmanaged files is allowed.
        if (utility::endsWith(currentFile, L".psc") && (currentFileLangID == scriptLangID || settings.compilerSettings.allowUnmanagedSource)) {
          auto [detectedGame, useAutoModeOutputDirectory] = detectGameType(currentFile, settings.compilerSettings);
          if (detectedGame != Game::Auto) {
            if (errorsWindow) {
              errorsWindow->clear();
              errorsWindow->hide();
            }
            if (errorAnnotator) {
              errorAnnotator->clear();
            }
            activeCompilationRequest = {
              .game = detectedGame,
              .bufferID = static_cast<npp_buffer_t>(host().npp(NPPM_GETCURRENTBUFFERID)),
              .filePath { currentFile },
              .useAutoModeOutputDirectory = useAutoModeOutputDirectory
            };
            isCompilingCurrentFile = true;
            setStatus(L"Compiling...");
            host().npp(NPPM_SAVECURRENTFILE);
            startCompiler(activeCompilationRequest);
          } else {
            setStatus(L"Cannot start compilation because no game is configured. Please at least enable one game in Settings dialog!");
          }
        } else {
          setStatus(L"File is not a Papyrus script processed by this lexer!");
        }
      } else {
        if (activeCompilationRequest.bufferID == static_cast<npp_buffer_t>(host().npp(NPPM_GETCURRENTBUFFERID))) {
          setStatus(L"Already compiling!");
        } else {
          setStatus(L"Can't start compilation due to active compilation of " + activeCompilationRequest.filePath);
        }
      }
    }

    void Plugin::startCompiler(const CompilationRequest& request) {
      try {
        const CompilerSettings& compilerSettings = settings.compilerSettings;
        const CompilerSettings::GameSettings& gameSettings = compilerSettings.gameSettings(request.game);
        const QString path = q(gameSettings.compilerPath);
        if (!QFileInfo(path).isFile()) {
          onCompilerNotFound();
          return;
        }

        // Determine output file directory
        std::wstring outputDirectory = gameSettings.outputDirectory;
        if (request.useAutoModeOutputDirectory) {
          if (QDir::isAbsolutePath(q(compilerSettings.autoModeOutputDirectory))) {
            outputDirectory = compilerSettings.autoModeOutputDirectory;
          } else {
            outputDirectory = w(QFileInfo(q(request.filePath)).absolutePath() + QLatin1Char('/') + q(compilerSettings.autoModeOutputDirectory));
          }
        }

        // Determine PapyrusCompiler's working directory
        QString workingDirectory = q(request.filePath);
        auto scriptName = Lexer::getScriptName(request.bufferID);
        auto scriptNameComponents = utility::split(scriptName, ":");
        for (size_t i = 0; i < scriptNameComponents.size(); ++i) {
          workingDirectory = QFileInfo(workingDirectory).absolutePath();
        }

        // Define compiler process.
        QStringList arguments {
          q(request.filePath),
          QStringLiteral("-i=") + q(gameSettings.importDirectories),
          QStringLiteral("-o=") + q(outputDirectory),
          QStringLiteral("-f=") + q(gameSettings.flagFile)
        };
        if (gameSettings.optimizeFlag) {
          arguments << QStringLiteral("-op");
        }
        if (gameSettings.releaseFlag) {
          arguments << QStringLiteral("-r");
        }
        if (gameSettings.finalFlag) {
          arguments << QStringLiteral("-final");
        }
        arguments << QProcess::splitCommand(q(gameSettings.additionalArguments));

        auto* process = new QProcess(mainWindow());
        process->setProgram(path);
        process->setArguments(arguments);
        process->setWorkingDirectory(workingDirectory);
        compilerProcess = process;
        QObject::connect(process, &QProcess::finished, process, [this, process, request, outputDirectory, scriptNameComponents](int, QProcess::ExitStatus) {
          process->deleteLater();
          onCompilerFinished(request, outputDirectory, scriptNameComponents);
        });
        QObject::connect(process, &QProcess::errorOccurred, process, [this, process](QProcess::ProcessError error) {
          if (error == QProcess::FailedToStart) {
            process->deleteLater();
            onOtherError(L"Error: " + w(process->errorString()), L"CreateProcess failed. Compilation stopped.");
          }
        });
        process->start();
      } catch (...) {
        onOtherError(L"Starting compiler failed.", L"Compilation stopped.");
      }
    }

    void Plugin::onCompilerFinished(const CompilationRequest& request, const std::wstring& outputDirectory, const std::vector<std::string>& scriptNameComponents) {
      QProcess* process = compilerProcess;
      if (!process) {
        return;
      }
      try {
        const CompilerSettings::GameSettings& gameSettings = settings.compilerSettings.gameSettings(request.game);
        const QByteArray errorOutput = process->readAllStandardError();
        if (!errorOutput.isEmpty()) {
          parseErrors(QString::fromLocal8Bit(errorOutput).toStdWString(), gameSettings, outputDirectory);
          return;
        }
        // Check stdout as well. This is for the rare case that compilation passed but somehow the compiler chokes at .pas file, when optimize flag is used.
        const std::wstring stdOutput = QString::fromLocal8Bit(process->readAllStandardOutput()).toStdWString();
        if (stdOutput.find(L"compilation failed") != std::wstring::npos) {
          parseErrors(stdOutput, gameSettings, outputDirectory);
          return;
        }
        // No error, check if anonymization is needed.
        if (gameSettings.anonynmizeFlag) {
          // Output file has the same name as script name (relative path is determined by namepsace), with file extension set as ".pex".
          QString outputFile = q(outputDirectory);
          for (const auto& scriptNameComponent : scriptNameComponents) {
            outputFile += QLatin1Char('/') + QString::fromStdString(scriptNameComponent);
          }
          outputFile += QStringLiteral(".pex");
          std::wstring errorMsg;
          if (anonymizeOutput(w(outputFile), errorMsg)) {
            onCompilationDone(true);
          } else {
            onAnonymizationFailed(errorMsg);
          }
        } else {
          onCompilationDone(false);
        }
      } catch (...) {
        onOtherError(L"Running compiler failed.", L"Compilation stopped.");
      }
    }

    bool Plugin::anonymizeOutput(const std::wstring& outputFile, std::wstring& errorMsg) {
      bool noError = true;
      std::fstream file;
      file.open(nplx::narrow(outputFile), std::ios::binary | std::ios::in | std::ios::out);
      auto autoCleanup = gsl::finally([&] { file.close(); });
      if (file.fail()) {
        errorMsg = nplx::widen(std::strerror(errno));
        noError = false;
      } else {
        // PEX file format (Skyrim & SSE in big endian, FO4 in little endian):
        //   Signature:         4 bytes. Value: 0xDEC057FA (Skyrim & Skyrim SE) or 0xFA57C0DE (Fallout 4)
        //   Major version:     1 byte.
        //   Minor version:     1 byte.
        //   Game ID:           2 bytes.
        //   Compilation time:  8 bytes.
        //   Script path size:  2 bytes.
        //   Script path:       n bytes.
        //   User name size:    2 bytes.
        //   User name:         n bytes.
        //   Host name size:    2 bytes.
        //   Host name:         n bytes.
        std::uint32_t signature {};
        file.read(reinterpret_cast<char*>(&signature), 4);
        if (signature == 0xDEC057FA || signature == 0xFA57C0DE) {
          bool isBigEndian = (signature == 0xDEC057FA);
          // Skip to "Script path size".
          file.seekg(16);
          // Anonymize "Script path", "User name" and "Host name".
          anonymizeCurrentField(file, isBigEndian);
          anonymizeCurrentField(file, isBigEndian);
          anonymizeCurrentField(file, isBigEndian);
        } else {
          errorMsg = L"Unknown PEX file format: " + outputFile;
          noError = false;
        }
      }
      return noError;
    }

    void Plugin::anonymizeCurrentField(std::fstream& file, bool isBigEndian) {
      // First read current field's size.
      int size = readSize(file, isBigEndian);
      if (size > 0) {
        // Switch to write mode and overwrite with dashes.
        file.seekp(file.tellg());
        std::string buffer(static_cast<size_t>(size), '-');
        file.write(buffer.data(), size);
        // Switch back to read mode.
        file.seekg(file.tellp());
      }
    }

    int Plugin::readSize(std::fstream& file, bool isBigEndian) {
      std::int16_t size {};
      char* bytes = reinterpret_cast<char*>(&size);
      file.read(bytes, 2);
      if (isBigEndian) {
        std::swap(bytes[0], bytes[1]);
      }
      return size;
    }

    void Plugin::parseErrors(const std::wstring& errorText, const CompilerSettings::GameSettings& gameSettings, const std::wstring& outputDirectory) {
      bool hasUnparsableLines = false;
      std::vector<Error> errors;
      std::wstringstream output(errorText);
      std::wstring line;
      while (std::getline(output, line)) {
        if (!line.empty() && line.back() == L'\r') {
          line.pop_back(); // NPLX: the Windows compiler writes CRLF
        }
        try {
          std::wstring lineError = line;
          Error error;
          bool isScriptError = false;
          if (utility::startsWith(lineError, L"<unknown>")) {
            error.file = L"<unknown>";
            lineError.erase(0, 10);
          } else {
            size_t fileExtIndex = utility::indexOf(lineError, L".psc(");
            if (fileExtIndex == std::string::npos && gameSettings.optimizeFlag) {
              fileExtIndex = utility::indexOf(lineError, L".pas(");
              isScriptError = true;
            }
            if (fileExtIndex != std::string::npos) {
              error.file = lineError.substr(0, fileExtIndex + 4);
              if (isScriptError) {
                error.file = w(q(outputDirectory) + QLatin1Char('/') + q(error.file)); // Papyrus compiler doesn't provide full path for .pas files
              }
              lineError.erase(0, fileExtIndex + 5);
            }
          }
          if (!error.file.empty()) {
            if (!isScriptError) { // .psc
              size_t indexComma = lineError.find_first_of(L',');
              error.line = std::stoi(lineError.substr(0, indexComma));
              size_t indexParenthesis = lineError.find_first_of(L')');
              error.column = std::stoi(lineError.substr(indexComma + 1, indexParenthesis - (indexComma - 1)));
              error.message = lineError.substr(indexParenthesis + 3);
            } else { // .pas
              size_t indexParenthesis = lineError.find_first_of(L')');
              error.line = std::stoi(lineError.substr(0, indexParenthesis));
              error.column = 1; // Papyrus compiler doesn't provide column info for .pas files
              error.message = lineError.substr(indexParenthesis + 4);
            }
            // Discard duplicate errors.
            auto iter = std::find_if(errors.begin(), errors.end(), [&](const auto& comparisionError) {
              return comparisionError.file == error.file && comparisionError.message == error.message && comparisionError.line == error.line && comparisionError.column == error.column;
            });
            if (iter == errors.end()) {
              errors.push_back(error);
            }
          }
        } catch (...) {
          hasUnparsableLines = true;
        }
      }
      if (errors.empty()) {
        // In the rare case when error cannot be parsed, send the whole output to error window.
        Error error;
        error.message = errorText;
        errors.push_back(error);
      }
      onCompilationFailed(&errors, hasUnparsableLines);
    }

    void Plugin::showSettings() {
      SettingsDialog dialog(settings, [this] {
        settings.saveSettings(settingsStorage);
        onSettingsUpdated();
      });
      dialog.exec();
    }

    void compileMenuFunc() { papyrusPlugin.compile(); }
    void goToMatchMenuFunc() { papyrusPlugin.goToMatch(); }
    void settingsMenuFunc() { papyrusPlugin.showSettings(); }
    void advancedMenuFunc() {} // Still need an empty func so the menu item is not a separator
    void aboutMenuFunc() { papyrusPlugin.showAbout(); }

    ShortcutKey compileKey {true, false, true, 'C'};
    ShortcutKey goToMatchKey {true, true, false, VK_OEM_5};

  } // namespace

} // namespace papyrus

// ---- the plugin exports (upstream PluginDefinition.cpp)
extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data) { papyrus::papyrusPlugin.setNppData(data); }

extern "C" NPLX_PLUGIN_EXPORT const char* getName() { return "Papyrus"; }

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* count) {
  using papyrus::papyrusPlugin;
  using Menu = papyrus::Plugin::Menu;
  FuncItem* funcs = papyrusPlugin.funcs;
  auto set = [&](Menu item, const char* name, PFUNCPLUGINCMD func, ShortcutKey* key) {
    FuncItem& f = funcs[std::to_underlying(item)];
    nplx::setItemName(f, name);
    f._pFunc = func;
    f._pShKey = key;
  };
  set(Menu::Compile, "Compile", papyrus::compileMenuFunc, &papyrus::compileKey);
  set(Menu::GoToMatch, "Go to matched keyword", papyrus::goToMatchMenuFunc, &papyrus::goToMatchKey);
  set(Menu::Options, "Settings...", papyrus::settingsMenuFunc, nullptr);
  set(Menu::Seperator1, "", nullptr, nullptr);
  set(Menu::Advanced, "Advanced", papyrus::advancedMenuFunc, nullptr);
  set(Menu::Seperator2, "", nullptr, nullptr);
  set(Menu::About, "About...", papyrus::aboutMenuFunc, nullptr);
  *count = std::to_underlying(Menu::COUNT);
  return funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notification) { papyrus::papyrusPlugin.onNotification(notification); }

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }

// ---- the Lexilla exports (upstream LexerDefinition.cpp)
extern "C" {

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void) { return 1; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int length) {
  if (!name || length <= 0) {
    return;
  }
  name[0] = '\0';
  if (index == 0) {
    std::strncpy(name, papyrus::Lexer::name(), static_cast<size_t>(length) - 1);
    name[length - 1] = '\0';
  }
}

NPLX_PLUGIN_EXPORT LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index) {
  return index == 0 ? papyrus::Lexer::factory : nullptr;
}

NPLX_PLUGIN_EXPORT Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* name) {
  return (name && std::strcmp(name, papyrus::Lexer::name()) == 0) ? papyrus::Lexer::factory() : nullptr;
}

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetNameSpace(void) { return ""; }

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetLibraryPropertyNames(void) { return ""; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char*, const char*) {}

} /* extern "C" */
