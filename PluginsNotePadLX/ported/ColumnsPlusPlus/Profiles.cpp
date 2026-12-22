// This file is part of Columns++ for Notepad++.
// Copyright 2023 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "ColumnsPlusPlus.h"
#include "Form.h"

#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>

namespace {

bool isBuiltIn(const std::wstring& name) {
    return !compareIgnoreCase(name, L"Classic") || !compareIgnoreCase(name, L"General") || !compareIgnoreCase(name, L"Tabular");
}

// Asks for a name; inUse, if given, tells whether a name cannot be used because there is a profile with it.
std::wstring askProfileName(QWidget* parent, bool rename, const std::function<bool(const std::wstring&)>& inUse) {
    Form form(rename ? "ColumnsPlusPlusProfileRename" : "ColumnsPlusPlusProfileSave",
              rename ? "Rename Elastic Tabstops Profile" : "Save Elastic Tabstops Profile", parent);
    auto* name = form.edit(form.row(), "profileName", rename ? "&New Profile name:" : "Profile name:", L"");
    name->setMinimumWidth(300);
    auto* message = form.label(form.top, " ", "profileMessage");
    std::wstring result;
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &form);
    form.top->addWidget(buttons);
    auto check = [&] {
        result = ws(name->text().trimmed());
        const char* problem = nullptr;
        if (!result.empty()) {
            if (result[0] == L'(' || result[0] == L'*') problem = "Profile names cannot begin with an open parenthesis or an asterisk.";
            else if (isBuiltIn(result))                 problem = "You cannot replace a built-in profile (Classic, General or Tabular).";
            else if (inUse && inUse(result))            problem = "This profile name is already in use.";
        }
        message->setText(problem ? problem : " ");
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!result.empty() && !problem);
    };
    check();
    QObject::connect(name, &QLineEdit::textChanged, &form, check);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &form, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &form, &QDialog::reject);
    return form.exec() == QDialog::Accepted ? result : L"";
}


class ProfileDialog : public Form {

    ColumnsPlusPlusData& data;
    const std::wstring   extension = data.getFileExtension();

    std::wstring name;             // the selected profile, or an empty string: "(not saved)"
    bool         changed = false;  // the settings shown are not those saved in the selected profile

    QComboBox    *select, *defaultProfile;
    QPushButton  *save;
    QCheckBox    *enableType, *leading, *lineUp, *eol, *override, *render, *disableType, *disableSize, *disableLines;
    QSpinBox     *tabSize, *space, *sizeValue, *linesValue;
    QButtonGroup *monospaced, *defaultRule;

    static constexpr int monospacedIds[3] = { ElasticTabsProfile::MonospaceAlways, ElasticTabsProfile::MonospaceNever, ElasticTabsProfile::MonospaceBest };

    void show(const ElasticTabsProfile& etp) {
        const QSignalBlocker b1(tabSize), b2(space);
        leading ->setChecked(etp.leadingTabsIndent);
        lineUp  ->setChecked(etp.lineUpAll);
        eol     ->setChecked(etp.treatEolAsTab);
        override->setChecked(etp.overrideTabSize);
        tabSize ->setValue(etp.minimumOrLeadingTabSize);
        space   ->setValue(etp.minimumSpaceBetweenColumns);
        for (int i = 0; i < 3; ++i) if (monospacedIds[i] == etp.monospace) monospaced->button(i)->setChecked(true);
        render  ->setChecked(etp.monospaceNoMnemonics);
        enableControls();
    }

    ElasticTabsProfile shown() const {
        ElasticTabsProfile etp;
        etp.leadingTabsIndent          = leading ->isChecked();
        etp.lineUpAll                  = lineUp  ->isChecked();
        etp.treatEolAsTab              = eol     ->isChecked();
        etp.overrideTabSize            = override->isChecked();
        etp.minimumOrLeadingTabSize    = tabSize ->value();
        etp.minimumSpaceBetweenColumns = space   ->value();
        etp.monospace                  = monospaced->checkedId() == 0 ? ElasticTabsProfile::MonospaceAlways
                                       : monospaced->checkedId() == 1 ? ElasticTabsProfile::MonospaceNever
                                                                      : ElasticTabsProfile::MonospaceBest;
        etp.monospaceNoMnemonics       = render  ->isChecked();
        return etp;
    }

    void enableControls() {
        tabSize       ->setEnabled(override->isChecked());
        render        ->setEnabled(monospaced->checkedId() != 1);
        defaultProfile->setEnabled(defaultRule->checkedId() == 2);
        sizeValue     ->setEnabled(disableSize ->isChecked());
        linesValue    ->setEnabled(disableLines->isChecked());
        enableType    ->setEnabled(!disableType->isChecked() && !name.empty() && !changed);
    }

    // fills the lists of profiles; the first entry of the upper one shows a profile which is not saved
    void listProfiles() {
        const QSignalBlocker blocker(select);
        const QString other = defaultProfile->currentText();
        select->clear();
        defaultProfile->clear();
        for (const auto& p : data.profiles) {
            select->addItem(qs(p.first));
            defaultProfile->addItem(qs(p.first));
        }
        if (name.empty() || changed) {
            select->insertItem(0, name.empty() ? QString("(not saved)") : "* " + qs(name));
            select->setCurrentIndex(0);
        }
        else select->setCurrentIndex(select->findText(qs(name)));
        defaultProfile->setCurrentIndex(std::max(0, defaultProfile->findText(other)));
        enableControls();
    }

    void selectProfile(const std::wstring& profile) {
        name    = profile;
        changed = false;
        auto p = data.extensionToProfile.find(extension);
        enableType->setChecked(p != data.extensionToProfile.end() && p->second == profile);
        listProfiles();
    }

    void checkIfChanged() {
        enableControls();
        if (name.empty() || !data.profiles.contains(name)) return;
        const bool differs = !(shown() == data.profiles[name]);
        if (differs == changed) return;
        changed = differs;
        listProfiles();
    }

    void saveAs() {
        const std::wstring saveName = askProfileName(this, false, {});
        if (saveName.empty()) return;
        if (data.profiles.contains(saveName)) {
            QMessageBox box(QMessageBox::Warning, "Save Elastic Tabstops Profile", "There is already a profile named " + qs(saveName) + ".\nDo you want to replace it?",
                            QMessageBox::Ok | QMessageBox::Cancel, this);
            box.setObjectName("ColumnsPlusPlusProfileReplace");
            box.setTextFormat(Qt::PlainText);
            box.setDefaultButton(QMessageBox::Cancel);
            if (box.exec() != QMessageBox::Ok) return;
        }
        data.profiles[saveName] = shown();
        selectProfile(saveName);
    }

    void rename() {
        const std::wstring newName = askProfileName(this, true, [this](const std::wstring& s) { return data.profiles.contains(s); });
        if (newName.empty()) return;
        auto node = data.profiles.extract(name);
        node.key() = newName;
        data.profiles.insert(std::move(node));
        for (auto& etp : data.extensionToProfile) if (etp.second == name) etp.second = newName;
        const bool isDefault = defaultProfile->currentText() == qs(name);
        selectProfile(newName);
        if (isDefault) defaultProfile->setCurrentIndex(defaultProfile->findText(qs(newName)));
    }

    void remove() {
        std::vector<std::wstring> uses;  // new files, files with no extension and extensions
        bool isDefault = false;
        for (const auto& etp : data.extensionToProfile) if (etp.second == name) {
            if (etp.first == L"*") isDefault = true;
            else uses.push_back(etp.first == L"" ? L"new files" : etp.first == L"." ? L"files with no extension" : L"\"*." + etp.first + L"\" files");
        }
        std::wstring message = L"Profile \"" + name + L"\"";
        if (!uses.empty()) message += L" is automatically enabled for " + (uses.size() == 1 ? uses[0] : std::to_wstring(uses.size()) + L" file extensions");
        if (isDefault) message += (uses.empty() ? L"" : L" and") + std::wstring(L" is set as the default profile");
        message = uses.empty() && !isDefault ? L"Are you sure you want to delete profile \"" + name + L"\"?" : message + L".\nAre you sure you want to delete it?";
        QMessageBox box(QMessageBox::Warning, "Delete Elastic Tabstops Profile", qs(message), QMessageBox::Yes | QMessageBox::No, this);
        box.setObjectName("ColumnsPlusPlusProfileDelete");
        box.setTextFormat(Qt::PlainText);
        if (box.exec() != QMessageBox::Yes) return;
        data.profiles.erase(name);
        std::erase_if(data.extensionToProfile, [this](const auto& etp) { return etp.second == name; });
        if (isDefault) {
            data.extensionToProfile[L"*"] = L"*";
            defaultRule->button(0)->setChecked(true);
        }
        selectProfile(L"");
    }

    bool accepted() {
        DocumentDataSettings& settings = data.settings;
        static_cast<ElasticTabsProfile&>(settings) = shown();
        data.disableOverSize  = disableSize ->isChecked() ? sizeValue ->value() : -sizeValue ->value();
        data.disableOverLines = disableLines->isChecked() ? linesValue->value() : -linesValue->value();
        settings.profileName  = changed ? L"" : name;
        auto& map = data.extensionToProfile;
        if (disableType->isChecked()) map[extension] = L"";
        else if (!settings.profileName.empty() && enableType->isChecked()) map[extension] = settings.profileName;
        else if (auto p = map.find(extension); p != map.end() && (p->second == settings.profileName || p->second == L"")) map.erase(p);
        map[L"*"] = defaultRule->checkedId() == 2 && defaultProfile->currentIndex() >= 0 ? ws(defaultProfile->currentText())
                  : defaultRule->checkedId() == 1                                        ? L""
                                                                                         : L"*";
        return true;
    }

public:

    ProfileDialog(ColumnsPlusPlusData& data) : Form("ColumnsPlusPlusProfile", "Elastic tabstops profile"), data(data) {

        auto* r = row();
        select = add(r, "profile", new QComboBox(this), "&Profile:");
        select->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        save = new QPushButton("&Save", this);
        save->setObjectName("save");
        save->setAutoDefault(false);
        r->addWidget(save);
        auto* menu = new QMenu(save);
        save->setMenu(menu);
        auto* saveAction   = menu->addAction("&Save");
        auto* saveAsAction = menu->addAction("Save &As...");
        auto* renameAction = menu->addAction("&Rename...");
        auto* deleteAction = menu->addAction("&Delete...");

        const std::wstring files = extension == L"" ? L"new files." : extension == L"." ? L"files with no extension." : L"*." + extension + L" files.";
        enableType = check(top, "enableFileType"  , ("&Automatically enable this profile when opening " + qs(files)).toUtf8(), false);
        leading    = check(top, "leadingTabs"     , "Use leading tabs for &indentation only; don't make them elastic.", false);
        lineUp     = check(top, "lineUpAll"       , "&Line up elastic tabstops throughout the entire document.", false);
        eol        = check(top, "treatEolAsTab"   , "Do not allow text &following the last tab on a line to span columns.", false);
        r = row();
        override   = check(r  , "overrideTabSize" , "Override default/language &tab size (used for indent or minimum):", false);
        r->addStretch();
        tabSize    = spin(r, "tabSize", nullptr, 1, 999, 4);
        r = row();
        space      = spin(r, "minimumSpace", "&Minimum space between elastic columns:", 1, 999, 2);
        r->insertStretch(1);
        r = row();
        label(r, "Apply monospaced font optimizations:");
        monospaced = radios(r, { { "monospacedYes", "&Yes" }, { "monospacedNo", "&No" },
                                 { "monospacedBest", data.guessMonospaced() ? "&Best estimate (Yes)" : "&Best estimate (No)" } }, 2);
        r->addStretch();
        render     = check(top, "monospaceNoMnemonics", "Don't show e&xpanded mnemonics for non-printing characters when monospaced.", true);

        auto* box = group("When opening an existing file without an explicit rule for its extension:");
        defaultRule = radios(box, { { "defaultKeep", "&keep the same settings as the last viewed tab." }, { "defaultDisable", "&disable elastic tabstops." } }, 0);
        r = row(box);
        auto* enableDefault = add(r, "defaultEnable", new QRadioButton("&enable this profile:", this));
        defaultRule->addButton(enableDefault, 2);
        defaultProfile = add(r, "defaultProfile", new QComboBox(this));
        defaultProfile->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        box = group("Disable elastic tabstops (applies to all profiles):");
        disableType  = check(box, "disableFileType", ("&when opening " + qs(files)).toUtf8(), false);
        r = row(box);
        disableSize  = check(r, "disableFileSize", "when opening files &over", data.disableOverSize > 0);
        sizeValue    = spin(r, "disableFileSizeValue", nullptr, 0, std::numeric_limits<int>::max(), std::abs(data.disableOverSize));
        label(r, "KB.");
        r->addStretch();
        r = row(box);
        disableLines = check(r, "disableFileLines", "when opening files o&ver", data.disableOverLines > 0);
        linesValue   = spin(r, "disableFileLinesValue", nullptr, 0, std::numeric_limits<int>::max(), std::abs(data.disableOverLines));
        label(r, "lines.");
        r->addStretch();

        show(data.settings);
        name = data.profiles.contains(data.settings.profileName) ? data.settings.profileName : L"";
        changed = !name.empty() && !(shown() == data.profiles[name]);
        listProfiles();
        defaultProfile->setCurrentIndex(std::max(0, defaultProfile->findText(qs(name))));

        const std::wstring rule = data.extensionToProfile.contains(L"*") ? data.extensionToProfile[L"*"] : L"*";
        if (rule == L"") defaultRule->button(1)->setChecked(true);
        else if (rule != L"*" && data.profiles.contains(rule)) {
            defaultRule->button(2)->setChecked(true);
            defaultProfile->setCurrentIndex(defaultProfile->findText(qs(rule)));
        }
        if (auto p = data.extensionToProfile.find(extension); p != data.extensionToProfile.end()) {
            disableType->setChecked(p->second == L"");
            enableType ->setChecked(p->second != L"" && p->second == data.settings.profileName);
        }
        enableControls();

        connect(select, &QComboBox::currentIndexChanged, this, [this] {
            const std::wstring selected = ws(select->currentText());
            if (!this->data.profiles.contains(selected)) return;
            show(this->data.profiles[selected]);
            selectProfile(selected);
        });
        for (QCheckBox* c : { leading, lineUp, eol, override, render }) connect(c, &QCheckBox::clicked, this, [this] { checkIfChanged(); });
        for (QSpinBox* s : { tabSize, space }) connect(s, &QSpinBox::valueChanged, this, [this] { checkIfChanged(); });
        connect(monospaced , &QButtonGroup::idClicked, this, [this] { checkIfChanged(); });
        connect(defaultRule, &QButtonGroup::idClicked, this, [this] { enableControls(); });
        for (QCheckBox* c : { disableType, disableSize, disableLines }) connect(c, &QCheckBox::clicked, this, [this] { enableControls(); });
        connect(menu, &QMenu::aboutToShow, this, [this, saveAction, renameAction, deleteAction] {
            const bool own = !name.empty() && !isBuiltIn(name);
            saveAction  ->setEnabled(own && changed);
            renameAction->setEnabled(own && !changed);
            deleteAction->setEnabled(own && !changed);
        });
        connect(saveAction, &QAction::triggered, this, [this] {
            this->data.profiles[name] = shown();
            selectProfile(name);
        });
        connect(saveAsAction, &QAction::triggered, this, [this] { saveAs(); });
        connect(renameAction, &QAction::triggered, this, [this] { rename(); });
        connect(deleteAction, &QAction::triggered, this, [this] { remove(); });

    }

    bool runDialog() { return run("elastic", [this] { return accepted(); }); }

};

}


void ColumnsPlusPlusData::showElasticProfile() {
    DocumentData* ddp = getDocument();
    if (!settings.elasticEnabled || !settings.overrideTabSize) ddp->tabOriginal = sci.TabWidth();
    ProfileDialog dialog(*this);
    if (dialog.runDialog()) {
        ddp->settings = settings;
        if (settings.elasticEnabled) {
            sci.SetTabWidth(settings.overrideTabSize ? settings.minimumOrLeadingTabSize : ddp->tabOriginal);
            analyzeTabstops(*ddp);
            setTabstops(*ddp);
        }
    }
}
