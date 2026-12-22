// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: upstream's dialog templates (NppS3.rc) and dialog procedures, rebuilt with Qt widgets; the same fields,
//       buttons, presets and checks. Test Connection still runs on a thread of its own and Close waits for it.
//       "Open Cache Folder" uses the desktop's file manager; the folder picker is a QFileDialog.

#include "Dialogs.h"

#include "NppS3Plugin.h"
#include "S3Qt.h"

#include "config/ProfileManager.h"
#include "ui/ErrorText.h"
#include "ui/I18n.h"
#include "util/Mime.h"
#include "util/StringUtil.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <cstring>
#include <iterator>
#include <thread>
#include <vector>

namespace npps3 {
namespace {

void Scrub(std::string& s)
{
    if (!s.empty())
        std::memset(s.data(), 0, s.size());
}

QLineEdit* NewEdit(const char* name)
{
    auto* e = new QLineEdit;
    e->setObjectName(QLatin1String(name));
    return e;
}

QPushButton* NewButton(const char* name, StrId text)
{
    auto* b = new QPushButton(Q(T(text)));
    b->setObjectName(QLatin1String(name));
    b->setAutoDefault(false);
    return b;
}

// ------------------------------------------------------------- profiles dialog

class ProfilesDialog : public QDialog
{
public:
    explicit ProfilesDialog(QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("NppS3Profiles"));
        setWindowTitle(Q(T(StrId::DlgProfilesTitle)));

        auto* grid = new QGridLayout(this);
        auto* left = new QVBoxLayout;
        left->addWidget(new QLabel(Q(T(StrId::LblProfileList))));
        m_list = new QListWidget;
        m_list->setObjectName(QStringLiteral("profileList"));
        left->addWidget(m_list, 1);
        auto* row = new QHBoxLayout;
        m_new = NewButton("newButton", StrId::BtnNew);
        m_duplicate = NewButton("duplicateButton", StrId::BtnDuplicate);
        row->addWidget(m_new);
        row->addWidget(m_duplicate);
        left->addLayout(row);
        m_delete = NewButton("deleteButton", StrId::BtnDelete);
        left->addWidget(m_delete);
        grid->addLayout(left, 0, 0);

        auto* form = new QGridLayout;
        auto label = [](StrId id) { return new QLabel(Q(T(id))); };
        m_name = NewEdit("nameEdit");
        m_provider = new QComboBox;
        m_provider->setObjectName(QStringLiteral("providerCombo"));
        m_provider->addItems({ QStringLiteral("Amazon S3"), QStringLiteral("Cloudflare R2"),
                               QStringLiteral("Custom S3 Compatible") });
        m_endpoint = NewEdit("endpointEdit");
        m_region = NewEdit("regionEdit");
        m_accessKey = NewEdit("accessKeyEdit");
        m_secret = NewEdit("secretEdit");
        m_secret->setEchoMode(QLineEdit::Password);
        m_bucket = NewEdit("bucketEdit");
        m_prefix = NewEdit("prefixEdit");
        m_pathStyle = new QCheckBox(Q(T(StrId::ChkPathStyle)));
        m_pathStyle->setObjectName(QStringLiteral("pathStyleCheck"));
        m_autoUpload = new QCheckBox(Q(T(StrId::ChkAutoUpload)));
        m_autoUpload->setObjectName(QStringLiteral("autoUploadCheck"));
        m_test = NewButton("testButton", StrId::BtnTest);
        auto* hint = label(StrId::LblSecretHint);
        hint->setWordWrap(true);
        form->addWidget(label(StrId::LblProfileName), 0, 0);
        form->addWidget(label(StrId::LblProvider), 0, 1);
        form->addWidget(m_name, 1, 0);
        form->addWidget(m_provider, 1, 1);
        form->addWidget(label(StrId::LblEndpoint), 2, 0, 1, 2);
        form->addWidget(m_endpoint, 3, 0, 1, 2);
        form->addWidget(label(StrId::LblRegion), 4, 0);
        form->addWidget(label(StrId::LblAccessKey), 4, 1);
        form->addWidget(m_region, 5, 0);
        form->addWidget(m_accessKey, 5, 1);
        form->addWidget(label(StrId::LblSecretKey), 6, 0, 1, 2);
        form->addWidget(m_secret, 7, 0, 1, 2);
        form->addWidget(hint, 8, 0, 1, 2);
        form->addWidget(label(StrId::LblDefaultBucket), 9, 0);
        form->addWidget(label(StrId::LblDefaultPrefix), 9, 1);
        form->addWidget(m_bucket, 10, 0);
        form->addWidget(m_prefix, 10, 1);
        form->addWidget(m_pathStyle, 11, 0);
        form->addWidget(m_autoUpload, 11, 1);
        form->addWidget(m_test, 12, 0);
        form->setRowStretch(13, 1);
        form->setColumnMinimumWidth(0, 200);
        form->setColumnMinimumWidth(1, 200);
        grid->addLayout(form, 0, 1);

        auto* bottom = new QHBoxLayout;
        bottom->addStretch(1);
        m_save = NewButton("saveButton", StrId::BtnSave);
        m_close = NewButton("closeButton", StrId::BtnClose);
        m_close->setDefault(true);
        bottom->addWidget(m_save);
        bottom->addWidget(m_close);
        grid->addLayout(bottom, 1, 0, 1, 2);

        connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
            if (m_filling)
                return;
            m_creatingNew = false;
            LoadFields();
        });
        connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { ConnectToSelected(); });
        connect(m_provider, &QComboBox::activated, this, [this](int) { ApplyProviderPreset(); });
        connect(m_new, &QPushButton::clicked, this, [this] { NewProfile(); });
        connect(m_duplicate, &QPushButton::clicked, this, [this] { Duplicate(); });
        connect(m_delete, &QPushButton::clicked, this, [this] { Delete(); });
        connect(m_save, &QPushButton::clicked, this, [this] { Save(); });
        connect(m_test, &QPushButton::clicked, this, [this] { Test(); });
        connect(m_close, &QPushButton::clicked, this, [this] { reject(); });

        FillList(NppS3Plugin::Instance().Profiles().Settings().activeProfileId);
        LoadFields();
    }

    ~ProfilesDialog() override
    {
        std::string s = m_secret->text().toStdString();
        Scrub(s);
    }

    std::string connectId;

    void reject() override
    {
        if (m_testRunning)
            return; // the test thread reports back to this dialog
        QDialog::reject();
    }

private:
    void FillList(const std::string& selectId)
    {
        m_filling = true;
        m_list->clear();
        const auto& profiles = NppS3Plugin::Instance().Profiles().Profiles();
        int select = -1;
        for (size_t i = 0; i < profiles.size(); ++i)
        {
            m_list->addItem(Q(Utf8ToWide(profiles[i].name)));
            if (profiles[i].id == selectId)
                select = static_cast<int>(i);
        }
        if (select < 0 && !profiles.empty())
            select = 0;
        m_list->setCurrentRow(select);
        m_filling = false;
    }

    void LoadFields()
    {
        auto& mgr = NppS3Plugin::Instance().Profiles();
        const int sel = m_list->currentRow();
        const auto& profiles = mgr.Profiles();
        Profile p; // defaults for "new"
        if (!m_creatingNew && sel >= 0 && sel < static_cast<int>(profiles.size()))
        {
            p = profiles[static_cast<size_t>(sel)];
            m_editingId = p.id;
        }
        else
            m_editingId.clear();

        m_name->setText(Q(Utf8ToWide(p.name)));
        m_provider->setCurrentIndex(static_cast<int>(p.provider));
        m_endpoint->setText(Q(Utf8ToWide(p.endpoint)));
        m_region->setText(Q(Utf8ToWide(p.region)));
        m_accessKey->setText(Q(Utf8ToWide(p.accessKeyId)));
        // the stored secret is shown masked, so the user sees it is set and can edit it
        std::string secret;
        if (!m_editingId.empty())
            if (auto stored = mgr.GetSecret(m_editingId))
                secret = *stored;
        m_secret->setText(QString::fromStdString(secret));
        Scrub(secret);
        m_bucket->setText(Q(Utf8ToWide(p.defaultBucket)));
        m_prefix->setText(Q(Utf8ToWide(p.defaultPrefix)));
        m_pathStyle->setChecked(p.pathStyle);
        m_autoUpload->setChecked(p.autoUploadOnSave);
    }

    Profile GatherFields() const
    {
        Profile p;
        p.id = m_editingId;
        p.name = m_name->text().toStdString();
        const int prov = m_provider->currentIndex();
        p.provider = prov == 0 ? Provider::AmazonS3 : prov == 1 ? Provider::CloudflareR2 : Provider::CustomS3;
        p.endpoint = Trim(m_endpoint->text().toStdString());
        p.region = Trim(m_region->text().toStdString());
        p.accessKeyId = Trim(m_accessKey->text().toStdString());
        p.defaultBucket = Trim(m_bucket->text().toStdString());
        p.defaultPrefix = m_prefix->text().toStdString();
        p.pathStyle = m_pathStyle->isChecked();
        p.autoUploadOnSave = m_autoUpload->isChecked();
        if (p.region.empty())
            p.region = p.provider == Provider::CloudflareR2 ? "auto" : "us-east-1";
        return p;
    }

    void ApplyProviderPreset()
    {
        const int prov = m_provider->currentIndex();
        const QString endpoint = m_endpoint->text();
        const QString region = m_region->text();
        if (prov == 1) // Cloudflare R2
        {
            if (endpoint.isEmpty())
                m_endpoint->setText(QStringLiteral("https://<ACCOUNT_ID>.r2.cloudflarestorage.com"));
            if (region.isEmpty() || region == QLatin1String("us-east-1"))
                m_region->setText(QStringLiteral("auto"));
        }
        else if (prov == 0) // Amazon S3
        {
            if (endpoint.isEmpty() || endpoint.contains(QLatin1String("r2.cloudflarestorage.com")))
                m_endpoint->setText(QStringLiteral("https://s3.us-east-1.amazonaws.com"));
            if (region.isEmpty() || region == QLatin1String("auto"))
                m_region->setText(QStringLiteral("us-east-1"));
        }
    }

    void ConnectToSelected()
    {
        if (m_editingId.empty())
            return;
        auto& mgr = NppS3Plugin::Instance().Profiles();
        mgr.Settings().activeProfileId = m_editingId;
        mgr.Save();
        connectId = m_editingId;
        accept();
    }

    void NewProfile()
    {
        m_creatingNew = true;
        m_editingId.clear();
        m_filling = true;
        m_list->setCurrentRow(-1);
        m_filling = false;
        LoadFields();
        m_provider->setCurrentIndex(1); // R2 default
        ApplyProviderPreset();
        m_pathStyle->setChecked(true);
        m_autoUpload->setChecked(true);
        m_name->setFocus();
    }

    void Duplicate()
    {
        if (m_editingId.empty())
            return;
        auto& mgr = NppS3Plugin::Instance().Profiles();
        const Profile* src = mgr.FindById(m_editingId);
        if (!src)
            return;
        Profile copy = *src;
        copy.id = ProfileManager::GenerateId();
        copy.name = src->name + WideToUtf8(T(StrId::ProfileCopySuffix));
        // the credential goes along so the duplicate is usable at once
        if (auto secret = mgr.GetSecret(src->id))
        {
            mgr.SetSecret(copy.id, *secret);
            Scrub(*secret);
        }
        mgr.AddOrUpdate(copy);
        mgr.Save();
        m_creatingNew = false;
        FillList(copy.id);
        LoadFields();
        m_name->setFocus();
        m_name->selectAll();
    }

    void Delete()
    {
        if (m_editingId.empty())
            return;
        auto& mgr = NppS3Plugin::Instance().Profiles();
        const Profile* p = mgr.FindById(m_editingId);
        if (!p)
            return;
        if (!Question(this, T(StrId::DlgProfilesTitle),
                      FormatMsg(T(StrId::MsgConfirmDeleteProfile), Utf8ToWide(p->name).c_str()), false, false))
            return;
        mgr.Remove(m_editingId);
        mgr.Save();
        m_creatingNew = false;
        FillList("");
        LoadFields();
    }

    void Save()
    {
        Profile p = GatherFields();
        if (p.name.empty() || p.endpoint.empty() || p.accessKeyId.empty())
        {
            Warn(this, T(StrId::DlgProfilesTitle), T(StrId::MsgFieldsRequired));
            return;
        }
        // the field always shows the stored secret: empty means the user cleared it
        std::string secret = m_secret->text().toStdString();
        if (secret.empty())
        {
            Warn(this, T(StrId::DlgProfilesTitle), T(StrId::MsgSecretRequired));
            return;
        }
        auto& mgr = NppS3Plugin::Instance().Profiles();
        if (p.id.empty())
            p.id = ProfileManager::GenerateId();
        mgr.SetSecret(p.id, secret);
        Scrub(secret);
        mgr.AddOrUpdate(p);
        if (mgr.Settings().activeProfileId.empty())
            mgr.Settings().activeProfileId = p.id;
        mgr.Save();
        m_creatingNew = false;
        m_editingId = p.id;
        FillList(p.id);
        Info(this, T(StrId::DlgProfilesTitle), T(StrId::MsgProfileSaved));
    }

    void Test()
    {
        if (m_testRunning)
            return;
        Profile p = GatherFields();
        if (p.endpoint.empty() || p.accessKeyId.empty())
        {
            Warn(this, T(StrId::DlgProfilesTitle), T(StrId::MsgFieldsRequired));
            return;
        }
        std::string secret = m_secret->text().toStdString();
        m_testRunning = true;
        m_test->setEnabled(false);
        m_close->setEnabled(false);
        QPointer<ProfilesDialog> self(this);
        // the network runs off the UI thread; the result comes back through PostUi
        std::thread([self, p, secret]() mutable {
            VoidResult r = NppS3Plugin::Instance().TestProfileConnection(p, secret);
            Scrub(secret);
            std::wstring detail = r.ok ? std::wstring() : DescribeErrorLocalized(r.error);
            const bool ok = r.ok;
            PostUi([self, ok, detail] {
                if (self)
                    self->TestDone(ok, detail);
            });
        }).detach();
    }

    void TestDone(bool ok, const std::wstring& detail)
    {
        m_testRunning = false;
        m_test->setEnabled(true);
        m_close->setEnabled(true);
        if (ok)
            Info(this, T(StrId::DlgProfilesTitle), T(StrId::MsgTestOk));
        else
            Error(this, T(StrId::DlgProfilesTitle), FormatMsg(T(StrId::MsgTestFail), detail.c_str()));
    }

    QListWidget* m_list = nullptr;
    QPushButton* m_new = nullptr;
    QPushButton* m_duplicate = nullptr;
    QPushButton* m_delete = nullptr;
    QLineEdit* m_name = nullptr;
    QComboBox* m_provider = nullptr;
    QLineEdit* m_endpoint = nullptr;
    QLineEdit* m_region = nullptr;
    QLineEdit* m_accessKey = nullptr;
    QLineEdit* m_secret = nullptr;
    QLineEdit* m_bucket = nullptr;
    QLineEdit* m_prefix = nullptr;
    QCheckBox* m_pathStyle = nullptr;
    QCheckBox* m_autoUpload = nullptr;
    QPushButton* m_test = nullptr;
    QPushButton* m_save = nullptr;
    QPushButton* m_close = nullptr;
    bool m_creatingNew = false;
    bool m_testRunning = false;
    bool m_filling = false;
    std::string m_editingId; // empty while creating a new profile
};

// ------------------------------------------------------------- settings dialog

const Lang kLangOrder[] = { Lang::Auto, Lang::EN, Lang::KO, Lang::JA, Lang::ZH, Lang::RU };
const wchar_t* const kLangNames[] = { L"Auto", L"English", L"한국어", L"日本語", L"中文", L"Русский" };

} // namespace

bool ShowProfilesDialog(QWidget* parent, std::string* connectProfileId)
{
    ProfilesDialog dlg(parent);
    dlg.exec();
    if (dlg.connectId.empty())
        return false;
    if (connectProfileId)
        *connectProfileId = dlg.connectId;
    return true;
}

void ShowSettingsDialog(QWidget* parent)
{
    auto& plugin = NppS3Plugin::Instance();
    QDialog dlg(parent);
    dlg.setObjectName(QStringLiteral("NppS3Settings"));
    dlg.setWindowTitle(Q(T(StrId::DlgSettingsTitle)));
    auto* layout = new QVBoxLayout(&dlg);

    auto* appearance = new QGroupBox(Q(T(StrId::GrpAppearance)));
    auto* appearanceForm = new QFormLayout(appearance);
    auto* lang = new QComboBox;
    lang->setObjectName(QStringLiteral("languageCombo"));
    for (const wchar_t* name : kLangNames)
        lang->addItem(Q(name));
    const Lang cur = LangFromString(plugin.Profiles().Settings().language);
    for (int i = 0; i < static_cast<int>(std::size(kLangOrder)); ++i)
        if (kLangOrder[i] == cur)
            lang->setCurrentIndex(i);
    appearanceForm->addRow(Q(T(StrId::LblLanguage)), lang);
    layout->addWidget(appearance);

    auto* cache = new QGroupBox(Q(T(StrId::GrpCache)));
    auto* cacheLayout = new QGridLayout(cache);
    auto* days = new QLineEdit(QString::number(plugin.Profiles().Settings().staleCacheDays));
    days->setObjectName(QStringLiteral("staleDaysEdit"));
    days->setValidator(new QIntValidator(0, 100000, days));
    days->setMaximumWidth(80);
    cacheLayout->addWidget(new QLabel(Q(T(StrId::LblStaleCacheDays))), 0, 0);
    cacheLayout->addWidget(days, 0, 1);
    auto* hint = new QLabel(Q(T(StrId::LblStaleCacheHint)));
    hint->setWordWrap(true);
    cacheLayout->addWidget(hint, 1, 0, 1, 3);
    cacheLayout->addWidget(new QLabel(Q(T(StrId::LblCacheLocation))), 2, 0, 1, 3);
    auto* location = new QLineEdit(Q(plugin.CacheRoot()));
    location->setObjectName(QStringLiteral("cacheLocationEdit"));
    location->setReadOnly(true);
    cacheLayout->addWidget(location, 3, 0, 1, 3);
    auto* open = NewButton("openCacheButton", StrId::BtnOpenCacheFolder);
    auto* clear = NewButton("clearCacheButton", StrId::BtnClearCacheNow);
    cacheLayout->addWidget(open, 4, 0);
    cacheLayout->addWidget(clear, 4, 1, 1, 2);
    layout->addWidget(cache);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* save = NewButton("saveButton", StrId::BtnSave);
    save->setDefault(true);
    auto* close = NewButton("closeButton", StrId::BtnClose);
    buttons->addWidget(save);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    QObject::connect(open, &QPushButton::clicked, &dlg, [&plugin] {
        QDir().mkpath(Q(plugin.CacheRoot()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(Q(plugin.CacheRoot())));
    });
    QObject::connect(clear, &QPushButton::clicked, &dlg, [&dlg, &plugin] {
        if (!Question(&dlg, T(StrId::DlgSettingsTitle), T(StrId::MsgConfirmClearCache)))
            return;
        const int removed = plugin.ClearCacheNow();
        Info(&dlg, T(StrId::DlgSettingsTitle), FormatMsg(T(StrId::MsgCacheCleared), removed));
    });
    QObject::connect(save, &QPushButton::clicked, &dlg, [&] {
        const int sel = lang->currentIndex();
        if (sel >= 0 && sel < static_cast<int>(std::size(kLangOrder)))
            plugin.Profiles().Settings().language = LangToString(kLangOrder[sel]);
        const int d = days->text().toInt();
        if (d >= 1)
            plugin.Profiles().Settings().staleCacheDays = d;
        plugin.Profiles().Save();
        plugin.ApplyLanguageSetting();
        dlg.accept();
    });
    QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::reject);
    dlg.exec();
}

bool ShowUploadDialog(QWidget* parent, const std::wstring& fileName, UploadDialogResult& out)
{
    auto& mgr = NppS3Plugin::Instance().Profiles();
    QDialog dlg(parent);
    dlg.setObjectName(QStringLiteral("NppS3Upload"));
    dlg.setWindowTitle(Q(T(StrId::DlgUploadTitle)));
    auto* form = new QFormLayout(&dlg);
    auto* profile = new QComboBox;
    profile->setObjectName(QStringLiteral("profileCombo"));
    auto* bucket = NewEdit("bucketEdit");
    auto* key = NewEdit("keyEdit");
    auto* contentType = NewEdit("contentTypeEdit");
    key->setMinimumWidth(320);
    form->addRow(Q(T(StrId::LblUploadProfile)), profile);
    form->addRow(Q(T(StrId::LblBucket)), bucket);
    form->addRow(Q(T(StrId::LblKey)), key);
    form->addRow(Q(T(StrId::LblContentType)), contentType);
    auto* box = new QDialogButtonBox;
    QPushButton* ok = box->addButton(Q(T(StrId::BtnOk)), QDialogButtonBox::AcceptRole);
    ok->setObjectName(QStringLiteral("okButton"));
    ok->setDefault(true);
    box->addButton(Q(T(StrId::BtnCancel)), QDialogButtonBox::RejectRole)->setObjectName(QStringLiteral("cancelButton"));
    form->addRow(box);

    std::vector<std::string> profileIds;
    int select = 0;
    for (const Profile& p : mgr.Profiles())
    {
        profile->addItem(Q(Utf8ToWide(p.name)));
        if (p.id == mgr.Settings().activeProfileId)
            select = static_cast<int>(profileIds.size());
        profileIds.push_back(p.id);
    }
    auto seed = [&] {
        const int sel = profile->currentIndex();
        if (sel < 0 || sel >= static_cast<int>(profileIds.size()))
            return;
        const Profile* p = mgr.FindById(profileIds[static_cast<size_t>(sel)]);
        if (!p)
            return;
        bucket->setText(Q(Utf8ToWide(p->defaultBucket)));
        const std::string k = p->defaultPrefix + WideToUtf8(fileName);
        key->setText(Q(Utf8ToWide(k)));
        contentType->setText(Q(Utf8ToWide(MimeTypeForKey(k))));
    };
    profile->setCurrentIndex(select);
    seed();
    QObject::connect(profile, &QComboBox::activated, &dlg, [&](int) { seed(); });
    QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(box, &QDialogButtonBox::accepted, &dlg, [&] {
        const int sel = profile->currentIndex();
        if (sel < 0 || sel >= static_cast<int>(profileIds.size()))
            return;
        out.profileId = profileIds[static_cast<size_t>(sel)];
        out.bucket = Trim(bucket->text().toStdString());
        out.key = key->text().toStdString();
        out.contentType = Trim(contentType->text().toStdString());
        if (out.bucket.empty() || out.key.empty())
            return;
        dlg.accept();
    });
    return dlg.exec() == QDialog::Accepted;
}

bool ShowInputDialog(QWidget* parent, const wchar_t* title, const wchar_t* label, std::wstring& value)
{
    QDialog dlg(parent);
    dlg.setObjectName(QStringLiteral("NppS3Input"));
    dlg.setWindowTitle(Q(title));
    auto* layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel(Q(label)));
    auto* edit = NewEdit("inputEdit");
    edit->setText(Q(value));
    edit->selectAll();
    edit->setMinimumWidth(320);
    layout->addWidget(edit);
    auto* box = new QDialogButtonBox;
    QPushButton* ok = box->addButton(Q(T(StrId::BtnOk)), QDialogButtonBox::AcceptRole);
    ok->setObjectName(QStringLiteral("okButton"));
    ok->setDefault(true);
    box->addButton(Q(T(StrId::BtnCancel)), QDialogButtonBox::RejectRole)->setObjectName(QStringLiteral("cancelButton"));
    layout->addWidget(box);
    QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    edit->setFocus();
    if (dlg.exec() != QDialog::Accepted)
        return false;
    value = W(edit->text());
    return !value.empty();
}

ConflictChoice ShowConflictDialog(QWidget* parent, const std::wstring& key, bool remoteGone)
{
    QMessageBox box(QMessageBox::Warning, Q(T(StrId::MsgConflictTitle)),
                    Q(FormatMsg(remoteGone ? T(StrId::MsgRemoteGoneBody) : T(StrId::MsgConflictBody), key.c_str())),
                    QMessageBox::NoButton, parent);
    box.setObjectName(QStringLiteral("NppS3Conflict"));
    QPushButton* overwrite = box.addButton(Q(T(StrId::BtnOverwrite)), QMessageBox::AcceptRole);
    overwrite->setObjectName(QStringLiteral("overwriteButton"));
    QPushButton* download = nullptr;
    if (!remoteGone) // a vanished object can only be written again
    {
        download = box.addButton(Q(T(StrId::BtnDownloadRemote)), QMessageBox::ActionRole);
        download->setObjectName(QStringLiteral("downloadRemoteButton"));
    }
    QPushButton* cancel = box.addButton(Q(T(StrId::BtnCancel)), QMessageBox::RejectRole);
    cancel->setObjectName(QStringLiteral("cancelButton"));
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == overwrite)
        return ConflictChoice::Overwrite;
    if (download && box.clickedButton() == download)
        return ConflictChoice::DownloadRemote;
    return ConflictChoice::Cancel;
}

bool ShowFolderPicker(QWidget* parent, const wchar_t* title, std::wstring& path)
{
    QFileDialog dlg(parent, title ? Q(title) : QString());
    dlg.setObjectName(QStringLiteral("NppS3FolderPicker"));
    dlg.setFileMode(QFileDialog::Directory);
    dlg.setOption(QFileDialog::ShowDirsOnly);
    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty())
        return false;
    path = W(dlg.selectedFiles().first());
    return true;
}

} // namespace npps3
