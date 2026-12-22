// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: upstream's NppS3Plugin.cpp on NotePadLX: the host is reached through the plugin kit (UTF-8/wchar_t messages),
//       message boxes, file dialogs and the clipboard are Qt's; the config is <plugins config>/NppS3/ and the cache
//       $XDG_CACHE_HOME/NppS3/Cache (upstream: %LOCALAPPDATA%\NppS3\Cache); paths use '/'. The menu is relabelled
//       through its QActions; the toolbar button uses icons/toolbar.png (the Silk folder with an upload arrow,
//       rendered once instead of drawn with GDI+ at run time). A listing that finishes after its tree node was
//       removed is dropped (upstream's TreeView ignored a stale HTREEITEM).

#include "NppS3Plugin.h"

#include "Dialogs.h"
#include "NplxPluginKit.h"
#include "plugin/Version.h"
#include "security/CredentialStore.h"
#include "ui/ErrorText.h"
#include "ui/I18n.h"
#include "util/Mime.h"
#include "util/StringUtil.h"

#include "PluginDockingQt.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QStandardPaths>
#include <QWidget>

#include <cstring>

namespace npps3 {
namespace {

void CopyTextToClipboard(const std::wstring& text)
{
    QGuiApplication::clipboard()->setText(Q(text));
}

void Scrub(std::string& s)
{
    if (!s.empty())
        std::memset(s.data(), 0, s.size());
}

std::wstring LeafOfPath(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L'/');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool FileExists(const std::wstring& path)
{
    return !path.empty() && QFileInfo::exists(Q(path));
}

// Parent prefix of "a/b/c.txt" is "a/b/"; of "a/b/" (prefix) is "a/".
std::string ParentPrefixOf(const std::string& key)
{
    std::string k = key;
    if (!k.empty() && k.back() == '/')
        k.pop_back();
    size_t slash = k.find_last_of('/');
    return slash == std::string::npos ? std::string() : k.substr(0, slash + 1);
}

std::string LeafNameOf(const std::string& key)
{
    std::string k = key;
    if (!k.empty() && k.back() == '/')
        k.pop_back();
    size_t slash = k.find_last_of('/');
    return slash == std::string::npos ? k : k.substr(slash + 1);
}

} // namespace

NppS3Plugin& NppS3Plugin::Instance()
{
    static NppS3Plugin instance;
    return instance;
}

std::wstring NppS3Plugin::ConfigDir() const
{
    const std::string base = nplx::host().pluginsConfigDir();
    if (base.empty())
        return {};
    const std::string dir = base + "/NppS3";
    QDir().mkpath(QString::fromStdString(dir));
    return Utf8ToWide(dir);
}

void NppS3Plugin::OnToolbarModification()
{
    if (m_showPanelCmdId == 0)
        return;
    static const std::string icon = PluginDir() + "/icons/toolbar.png";
    static const std::string iconDark = PluginDir() + "/icons/toolbar_dark.png";
    toolbarIconsWithDarkMode icons{ nullptr, icon.c_str(), iconDark.c_str() };
    nplx::host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(m_showPanelCmdId),
                     reinterpret_cast<LPARAM>(&icons));
}

void NppS3Plugin::OnReady()
{
    if (m_started)
        return;

    std::wstring configDir = ConfigDir();
    if (configDir.empty())
        return;

    m_profiles.SetConfigFile(configDir + L"/NppS3.xml");
    m_profiles.Load();
    m_documents.SetStoreFile(configDir + L"/Documents.xml");
    m_documents.Load();
    // Loaded before any transfer starts so an upload interrupted by a previous
    // session can resume instead of restarting.
    m_uploadJournal.SetFile(configDir + L"/Uploads.xml");

    CredentialStore::SetFallbackFile(configDir + L"/Credentials");
    const QString cacheBase = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    std::wstring cacheRoot = !cacheBase.isEmpty() ? W(cacheBase) + L"/NppS3/Cache" : configDir + L"/Cache";
    m_cache.SetRoot(cacheRoot);

    ApplyLanguageSetting();

    // Route log lines to the panel on the GUI thread (worker-safe).
    Log::Instance().SetSink([this](LogLevel level, const std::wstring& text) {
        PostUi([this, level, text] {
            if (m_panel.IsCreated())
                m_panel.AppendLog(level, text);
        });
    });

    m_transfers = std::make_unique<TransferManager>(this);
    m_transfers->SetUploadJournal(&m_uploadJournal);
    m_transfers->Start();

    // Drop mappings whose cache file disappeared, then prune stale cache
    // files not referenced by any mapping.
    for (const RemoteDocument& d : m_documents.All())
    {
        if (!FileExists(d.localPath))
            m_documents.Remove(d.localPath);
    }
    m_documents.Save();
    m_cache.CleanupStale(m_profiles.Settings().staleCacheDays,
                         [this](const std::wstring& path) {
                             return m_documents.FindByLocalPath(path) != nullptr;
                         });

    m_started = true;
    LocalizeMenu();
}

void NppS3Plugin::ApplyLanguageSetting()
{
    Lang lang = LangFromString(m_profiles.Settings().language);
    if (lang == Lang::Auto)
    {
        // Follow the Notepad++ native language.
        int len = static_cast<int>(nplx::host().npp(NPPM_GETNATIVELANGFILENAME, 0, 0));
        std::string file;
        if (len > 0)
        {
            file.resize(static_cast<size_t>(len) + 1);
            nplx::host().npp(NPPM_GETNATIVELANGFILENAME, file.size(), reinterpret_cast<LPARAM>(file.data()));
            file.resize(std::strlen(file.c_str()));
        }
        SetLanguage(DetectLanguage(file));
    }
    else
    {
        SetLanguage(lang);
    }

    if (m_started)
    {
        LocalizeMenu();
        m_panel.Relocalize();
        if (!m_connected)
            UpdateTreeRoot();
    }
}

void NppS3Plugin::LocalizeMenu()
{
    // FuncItem labels are fixed at load time; relabel the live menu actions.
    QWidget* window = MainWindow();
    if (!window || m_showPanelCmdId == 0)
        return;
    const struct { int offset; StrId id; } items[] = {
        {0, StrId::MenuShowPanel},
        {1, StrId::MenuUploadCurrent},
        {2, StrId::MenuProfiles},
        {3, StrId::MenuSettings},
        {4, StrId::MenuAbout},
    };
    for (QAction* a : window->findChildren<QAction*>())
    {
        if (a->menu())
            continue;
        for (const auto& it : items)
            if (a->data().toInt() == m_showPanelCmdId + it.offset)
                a->setText(Q(T(it.id)));
    }
}

void NppS3Plugin::OnShutdown()
{
    if (!m_started)
        return;
    m_started = false;

    // Order matters: stop producing events, then detach sinks, then persist.
    if (m_transfers)
    {
        m_transfers->Shutdown();
        m_transfers.reset();
    }
    Log::Instance().SetSink(nullptr);
    m_profiles.Save();
    m_documents.Save();
    Scrub(m_activeConfig.secretAccessKey);
    m_panel.Destroy();
}

void NppS3Plugin::OnNotification(SCNotification* n)
{
    if (!n)
        return;
    switch (n->nmhdr.code)
    {
    case NPPN_READY:
        OnReady();
        break;
    case NPPN_TBMODIFICATION:
        OnToolbarModification();
        break;
    case NPPN_SHUTDOWN:
        OnShutdown();
        break;
    case NPPN_FILESAVED:
        if (m_started)
            HandleFileSaved(static_cast<uintptr_t>(n->nmhdr.idFrom));
        break;
    case NPPN_FILECLOSED:
        // Keep the mapping: reopening the cached file re-links automatically.
        break;
    default:
        break;
    }
}

// ------------------------------------------------------------------ commands

void NppS3Plugin::CmdShowPanel()
{
    if (!m_started)
        return;

    if (!m_panel.IsCreated() && !m_panel.Create())
        return;

    if (!m_panelRegistered)
    {
        static std::string title;
        title = WideToUtf8(T(StrId::PanelTitle));
        static DockedWidgetData data{};
        data.hClient = m_panel.Handle();
        data.pszName = title.c_str();
        data.dlgID = 0; // index of the Show-panel FuncItem
        data.uMask = DWS_DF_CONT_RIGHT;
        data.pszModuleName = "NppS3.so";
        nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
        m_panelRegistered = true;
        m_panel.ReloadProfiles();
        UpdateTreeRoot();
    }

    if (m_panelVisible)
    {
        m_panelVisible = false;
        nplx::host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(m_panel.Handle()));
    }
    else
    {
        m_panelVisible = true;
        nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(m_panel.Handle()));
    }
    UpdateShowPanelCheck(m_panelVisible);
}

void NppS3Plugin::OnPanelClosedByUser()
{
    // the dock was closed with its own button
    if (m_panelVisible)
    {
        m_panelVisible = false;
        UpdateShowPanelCheck(false);
    }
}

void NppS3Plugin::UpdateShowPanelCheck(bool shown)
{
    if (m_showPanelCmdId != 0)
        nplx::host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(m_showPanelCmdId), shown ? TRUE : FALSE);
}

void NppS3Plugin::CmdUploadCurrent()
{
    if (!m_started)
        return;
    if (m_profiles.Profiles().empty())
    {
        Info(MainWindow(), T(StrId::PanelTitle), T(StrId::MsgNoProfile));
        return;
    }
    std::wstring docPath = CurrentDocPath();
    if (!FileExists(docPath))
    {
        Info(MainWindow(), T(StrId::PanelTitle), T(StrId::MsgNoDocument));
        return;
    }

    std::wstring fileName = LeafOfPath(docPath);

    UploadDialogResult res;
    if (!ShowUploadDialog(MainWindow(), fileName, res))
        return;

    const Profile* p = m_profiles.FindById(res.profileId);
    if (!p)
        return;
    StorageError error;
    S3Config cfg = BuildConfig(*p, &error);
    if (error.kind != ErrorKind::None)
    {
        Error(MainWindow(), T(StrId::MsgErrorTitle), DescribeErrorLocalized(error).c_str());
        return;
    }

    TransferRequest req;
    req.op = TransferOp::Upload;
    req.s3 = cfg;
    req.bucket = res.bucket;
    req.key = res.key;
    req.localPath = docPath;
    req.contentType = res.contentType.empty() ? MimeTypeForKey(res.key) : res.contentType;

    PendingAction action;
    action.kind = ActionKind::UploadManual;
    action.bucket = res.bucket;
    action.key = res.key;
    LogUploadResumeHint(res.bucket, res.key, true);
    Enqueue(std::move(req), action);
}

void NppS3Plugin::CmdProfiles()
{
    if (!m_started)
        return;
    std::string connectId;
    const bool connectRequested = ShowProfilesDialog(MainWindow(), &connectId);
    m_panel.ReloadProfiles();

    if (connectRequested && !connectId.empty())
    {
        m_panel.SelectProfile(connectId);
        if (m_connected)
            Disconnect();
        m_profiles.Settings().activeProfileId = connectId;
        ConnectActiveProfile();
        return;
    }
    if (!m_connected)
        UpdateTreeRoot();
}

void NppS3Plugin::CmdSettings()
{
    if (!m_started)
        return;
    ShowSettingsDialog(MainWindow());
}

int NppS3Plugin::ClearCacheNow()
{
    return m_cache.RemoveAll([this](const std::wstring& path) {
        return m_documents.FindByLocalPath(path) != nullptr;
    });
}

void NppS3Plugin::CmdAbout()
{
    // NPLX: the shared NotePadLX About box; upstream's localized body without its first paragraph (name and version)
    std::wstring body = FormatMsg(T(StrId::AboutBody), std::wstring(NPPS3_VERSION_WSTR));
    const size_t first = body.find(L"\n\n");
    if (first != std::wstring::npos)
        body = body.substr(first + 2);
    nplx::showAbout(NPLX_PORT_INFO, nplx::narrow(body), MainWindow());
}

// ----------------------------------------------------------------- connection

const Profile* NppS3Plugin::ActiveProfile() const
{
    return m_profiles.FindById(m_profiles.Settings().activeProfileId);
}

S3Config NppS3Plugin::BuildConfig(const Profile& p, StorageError* error) const
{
    S3Config cfg;
    cfg.endpoint = p.endpoint;
    cfg.region = p.region.empty() ? "auto" : p.region;
    cfg.accessKeyId = p.accessKeyId;
    cfg.pathStyle = p.pathStyle;
    auto secret = m_profiles.GetSecret(p.id);
    if (!secret)
    {
        if (error)
        {
            error->kind = ErrorKind::InvalidCredentials;
            error->detail = ErrorDetail::NoStoredCredential;
            error->message = "No stored credential for this profile";
        }
        return cfg;
    }
    cfg.secretAccessKey = *secret;
    return cfg;
}

VoidResult NppS3Plugin::TestProfileConnection(const Profile& p, const std::string& secretOverride)
{
    S3Config cfg;
    cfg.endpoint = p.endpoint;
    cfg.region = p.region.empty() ? "auto" : p.region;
    cfg.accessKeyId = p.accessKeyId;
    cfg.pathStyle = p.pathStyle;
    if (!secretOverride.empty())
    {
        cfg.secretAccessKey = secretOverride;
    }
    else
    {
        auto secret = m_profiles.GetSecret(p.id);
        if (!secret)
        {
            StorageError e;
            e.kind = ErrorKind::InvalidCredentials;
            e.detail = ErrorDetail::NoStoredCredential;
            e.message = "No stored credential for this profile";
            return VoidResult::Failure(e);
        }
        cfg.secretAccessKey = *secret;
    }
    cfg.maxRetries = 1;
    S3Client client(cfg);
    VoidResult r = client.TestConnection(p.defaultBucket);
    Scrub(cfg.secretAccessKey);
    return r;
}

void NppS3Plugin::OnProfileSelectionChanged(const std::string& profileId)
{
    if (profileId.empty() || profileId == m_profiles.Settings().activeProfileId)
        return;
    m_profiles.Settings().activeProfileId = profileId;
    m_profiles.Save();
    m_connected = false;
    m_panel.SetConnectedUi(false);
    UpdateTreeRoot();
}

void NppS3Plugin::UpdateTreeRoot()
{
    if (!m_panel.IsCreated())
        return;
    const Profile* p = ActiveProfile();
    if (!p)
    {
        m_panel.ResetRoot(T(StrId::TreeNoProfile), false);
        return;
    }
    if (!m_connected)
    {
        m_panel.ResetRoot(FormatMsg(T(StrId::TreeDisconnected), Utf8ToWide(p->name)), false);
        return;
    }
    m_panel.ResetRoot(Utf8ToWide(p->name), true);
}

void NppS3Plugin::Disconnect()
{
    m_connected = false;
    m_panel.SetConnectedUi(false);
    Scrub(m_activeConfig.secretAccessKey);
    m_activeConfig = S3Config{};
    UpdateTreeRoot();
}

void NppS3Plugin::ConnectActiveProfile()
{
    if (m_connected)
    {
        Disconnect();
        return;
    }
    const Profile* p = ActiveProfile();
    if (!p)
    {
        Info(MainWindow(), T(StrId::PanelTitle), T(StrId::MsgNoProfile));
        return;
    }
    StorageError error;
    S3Config cfg = BuildConfig(*p, &error);
    if (error.kind != ErrorKind::None)
    {
        Error(MainWindow(), T(StrId::MsgErrorTitle), DescribeErrorLocalized(error).c_str());
        return;
    }
    m_activeConfig = cfg;
    m_panel.ResetRoot(T(StrId::TreeConnecting), false);

    TransferRequest req;
    req.op = TransferOp::TestConnection;
    req.s3 = cfg;
    req.bucket = p->defaultBucket;
    req.displayLabel = Utf8ToWide(p->name);

    PendingAction action;
    action.kind = ActionKind::ConnectTest;
    Enqueue(std::move(req), action);
}

// -------------------------------------------------------------------- listing

unsigned long long NppS3Plugin::Enqueue(TransferRequest req, PendingAction action)
{
    if (!m_transfers)
        return 0;
    unsigned long long id = m_transfers->Enqueue(std::move(req));
    if (id != 0)
        m_pending[id] = action;
    return id;
}

void NppS3Plugin::RefreshTree()
{
    if (!m_connected)
    {
        ConnectActiveProfile();
        return;
    }
    const Profile* p = ActiveProfile();
    if (!p)
        return;

    UpdateTreeRoot();
    if (p->defaultBucket.empty())
    {
        m_panel.SetPlaceholder(m_panel.RootItem(), T(StrId::TreeLoading));
        TransferRequest req;
        req.op = TransferOp::ListBuckets;
        req.s3 = m_activeConfig;
        req.displayLabel = Utf8ToWide(p->name);
        PendingAction action;
        action.kind = ActionKind::ListBucketsRoot;
        Enqueue(std::move(req), action);
    }
    else
    {
        HTREEITEM bucketItem = m_panel.AddBucket(p->defaultBucket);
        RequestChildren(bucketItem);
    }
}

void NppS3Plugin::StartListing(HTREEITEM item, const std::string& bucket,
                               const std::string& prefix, const std::string& token, int page)
{
    TransferRequest req;
    req.op = TransferOp::List;
    req.s3 = m_activeConfig;
    req.bucket = bucket;
    req.prefix = prefix;
    req.delimiter = "/";
    req.continuationToken = token;
    req.maxKeys = 1000;

    PendingAction action;
    action.kind = ActionKind::ListNode;
    action.item = item;
    action.bucket = bucket;
    action.key = prefix;
    action.page = page;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::RequestChildren(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->loading || !m_connected)
        return;
    if (data->kind != NodeKind::Bucket && data->kind != NodeKind::Prefix)
        return;

    std::string prefix = data->key;
    if (data->kind == NodeKind::Bucket)
    {
        const Profile* p = ActiveProfile();
        prefix = (p && !p->defaultPrefix.empty()) ? p->defaultPrefix : std::string();
    }
    m_panel.SetNodeLoading(item, true);
    m_panel.SetPlaceholder(item, T(StrId::TreeLoading));
    StartListing(item, data->bucket, prefix, "", 0);
}

void NppS3Plugin::RefreshNode(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind == NodeKind::Object)
        return;
    m_panel.RemoveChildren(item);
    RequestChildren(item);
}

void NppS3Plugin::RefreshParentOfKey(const std::string& bucket, const std::string& key)
{
    HTREEITEM bucketItem = m_panel.FindBucketNode(bucket);
    if (!bucketItem)
        return;
    std::string parent = ParentPrefixOf(key);
    HTREEITEM node = parent.empty() ? bucketItem
                                    : m_panel.FindChildPrefixNode(bucketItem, parent);
    if (node)
        RefreshNode(node);
}

// ------------------------------------------------------------- object actions

void NppS3Plugin::OpenObject(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Object || !m_connected)
        return;
    const Profile* p = ActiveProfile();
    if (!p)
        return;

    std::wstring localPath = m_cache.LocalPathFor(p->id, data->bucket, data->key);
    if (!CacheManager::EnsureParentDirs(localPath))
        return;

    TransferRequest req;
    req.op = TransferOp::Download;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = data->key;
    req.localPath = localPath;

    PendingAction action;
    action.kind = ActionKind::DownloadOpen;
    action.bucket = data->bucket;
    action.key = data->key;
    action.localPath = localPath;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::DownloadObjectAs(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Object || !m_connected)
        return;

    std::wstring suggested = Utf8ToWide(LeafNameOf(data->key));
    QFileDialog dlg(MainWindow(), Q(T(StrId::CtxDownloadAs)));
    dlg.setObjectName(QStringLiteral("NppS3SaveAs"));
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    dlg.setFileMode(QFileDialog::AnyFile);
    dlg.selectFile(Q(suggested));
    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty())
        return;
    const std::wstring fileBuf = W(dlg.selectedFiles().first());

    TransferRequest req;
    req.op = TransferOp::Download;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = data->key;
    req.localPath = fileBuf;

    PendingAction action;
    action.kind = ActionKind::DownloadAs;
    action.bucket = data->bucket;
    action.key = data->key;
    action.localPath = fileBuf;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::DownloadPrefixAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || !m_connected)
        return;
    if (data->kind != NodeKind::Prefix && data->kind != NodeKind::Bucket)
        return;

    // A bucket node downloads the profile's prefix scope, matching what the
    // tree shows under it.
    std::string prefix = data->key;
    if (data->kind == NodeKind::Bucket)
    {
        const Profile* p = ActiveProfile();
        prefix = (p && !p->defaultPrefix.empty()) ? p->defaultPrefix : std::string();
    }

    std::wstring label = prefix.empty() ? Utf8ToWide(data->bucket) : Utf8ToWide(prefix);
    std::wstring msg = FormatMsg(T(StrId::MsgConfirmDownloadFolder), label);
    if (!Question(MainWindow(), T(StrId::PanelTitle), msg.c_str(), true, false))
        return;

    std::wstring dir;
    if (!ShowFolderPicker(MainWindow(), T(StrId::CtxDownloadFolder), dir))
        return;
    while (dir.size() > 1 && dir.back() == L'/')
        dir.pop_back();

    // Put the objects under a folder named after the prefix leaf so a download
    // never scatters files directly into the chosen directory.
    std::string leaf = LeafNameOf(prefix.empty() ? data->bucket : prefix);
    if (!leaf.empty())
        dir += L"/" + CacheManager::SanitizeComponent(Utf8ToWide(leaf), 100);

    TransferRequest req;
    req.op = TransferOp::List;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.prefix = prefix;
    req.maxKeys = 1000;

    PendingAction action;
    action.kind = ActionKind::DownloadPrefixPage;
    action.bucket = data->bucket;
    action.key = prefix;
    action.localPath = dir;
    action.bulk = std::make_shared<BulkState>();
    action.bulk->kind = BulkKind::FolderDownload;
    action.bulk->label = label;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::AbortIncompleteUploadsAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || !m_connected)
        return;
    if (data->kind != NodeKind::Prefix && data->kind != NodeKind::Bucket)
        return;

    std::string prefix = data->kind == NodeKind::Bucket ? std::string() : data->key;
    std::wstring label = prefix.empty() ? Utf8ToWide(data->bucket) : Utf8ToWide(prefix);
    std::wstring msg = FormatMsg(T(StrId::MsgConfirmAbortUploads), label);
    if (!Question(MainWindow(), T(StrId::PanelTitle), msg.c_str()))
        return;

    auto bulk = std::make_shared<BulkState>();
    bulk->kind = BulkKind::AbortUploads;
    bulk->label = label;

    // The journal knows the exact keys this installation started uploads for,
    // which matters because some providers (MinIO) only answer
    // ListMultipartUploads for a full object key, not an arbitrary prefix.
    for (const UploadJournalEntry& entry : m_uploadJournal.Entries())
    {
        if (entry.bucket != data->bucket || !StartsWith(entry.key, prefix))
            continue;
        TransferRequest req;
        req.op = TransferOp::AbortMultipartUpload;
        req.s3 = m_activeConfig;
        req.bucket = entry.bucket;
        req.key = entry.key;
        req.uploadId = entry.uploadId;

        PendingAction a;
        a.kind = ActionKind::AbortIncompleteUpload;
        a.bucket = entry.bucket;
        a.key = entry.key;
        a.dstKey = entry.uploadId;
        a.bulk = bulk;
        bulk->claimed.insert(entry.key + "\n" + entry.uploadId);
        ++bulk->pending;
        Enqueue(std::move(req), a);
    }

    TransferRequest req;
    req.op = TransferOp::ListMultipartUploads;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.prefix = prefix;

    PendingAction action;
    action.kind = ActionKind::ListIncompleteUploads;
    action.bucket = data->bucket;
    action.key = prefix;
    action.bulk = bulk;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::DeleteObjectAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Object || !m_connected)
        return;

    std::wstring msg = FormatMsg(T(StrId::MsgConfirmDeleteObject), Utf8ToWide(data->key));
    if (!Question(MainWindow(), T(StrId::PanelTitle), msg.c_str()))
        return;

    TransferRequest req;
    req.op = TransferOp::Delete;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = data->key;

    PendingAction action;
    action.kind = ActionKind::DeleteOne;
    action.bucket = data->bucket;
    action.key = data->key;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::DeletePrefixAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Prefix || !m_connected)
        return;

    std::wstring msg = FormatMsg(T(StrId::MsgConfirmDeletePrefix), Utf8ToWide(data->key));
    if (!Question(MainWindow(), T(StrId::PanelTitle), msg.c_str()))
        return;

    // Page through the prefix (no delimiter) and delete each object.
    TransferRequest req;
    req.op = TransferOp::List;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.prefix = data->key;
    req.maxKeys = 1000;

    PendingAction action;
    action.kind = ActionKind::DeletePrefixPage;
    action.bucket = data->bucket;
    action.key = data->key;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::RenameObjectAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Object || !m_connected)
        return;

    std::wstring newName = Utf8ToWide(LeafNameOf(data->key));
    if (!ShowInputDialog(MainWindow(), T(StrId::DlgRenameTitle),
                         T(StrId::LblName), newName))
        return;

    std::string dstKey = ParentPrefixOf(data->key) + WideToUtf8(newName);
    if (dstKey == data->key)
        return;

    // Copy first; the source is deleted only after the copy succeeds.
    TransferRequest req;
    req.op = TransferOp::Copy;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = data->key;
    req.dstBucket = data->bucket;
    req.dstKey = dstKey;

    PendingAction action;
    action.kind = ActionKind::RenameCopy;
    action.bucket = data->bucket;
    action.key = data->key;
    action.dstKey = dstKey;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::NewFileAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind == NodeKind::Object || !m_connected)
        return;

    std::wstring name;
    if (!ShowInputDialog(MainWindow(), T(StrId::DlgNewFileTitle),
                         T(StrId::LblName), name))
        return;

    std::string base = data->kind == NodeKind::Bucket ? std::string() : data->key;
    std::string key = base + WideToUtf8(name);

    TransferRequest req;
    req.op = TransferOp::UploadBytes;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = key;
    req.data.clear(); // zero-byte object
    req.contentType = MimeTypeForKey(key);

    PendingAction action;
    action.kind = ActionKind::CreateObject;
    action.bucket = data->bucket;
    action.key = key;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::NewFolderAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind == NodeKind::Object || !m_connected)
        return;

    std::wstring name;
    if (!ShowInputDialog(MainWindow(), T(StrId::DlgNewFolderTitle),
                         T(StrId::LblName), name))
        return;

    // Folder = zero-byte marker object with a trailing slash. The browser
    // itself relies on delimiter listing, not on markers.
    std::string base = data->kind == NodeKind::Bucket ? std::string() : data->key;
    std::string key = base + WideToUtf8(name);
    if (key.empty() || key.back() != '/')
        key += '/';

    TransferRequest req;
    req.op = TransferOp::UploadBytes;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = key;
    req.data.clear();
    req.contentType = "application/x-directory";

    PendingAction action;
    action.kind = ActionKind::CreateObject;
    action.bucket = data->bucket;
    action.key = key;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::UploadFileHereAsk(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind == NodeKind::Object || !m_connected)
        return;

    QFileDialog dlg(MainWindow(), Q(T(StrId::CtxUploadHere)));
    dlg.setObjectName(QStringLiteral("NppS3UploadFile"));
    dlg.setFileMode(QFileDialog::ExistingFile);
    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty())
        return;
    const std::wstring fileBuf = W(dlg.selectedFiles().first());
    std::string name = WideToUtf8(LeafOfPath(fileBuf));
    std::string base = data->kind == NodeKind::Bucket ? std::string() : data->key;
    std::string key = base + name;

    TransferRequest req;
    req.op = TransferOp::Upload;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = key;
    req.localPath = fileBuf;
    req.contentType = MimeTypeForKey(key);

    PendingAction action;
    action.kind = ActionKind::UploadManual;
    action.bucket = data->bucket;
    action.key = key;
    LogUploadResumeHint(data->bucket, key, true);
    Enqueue(std::move(req), action);
}

void NppS3Plugin::CopyKeyToClipboard(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data)
        return;
    CopyTextToClipboard(Utf8ToWide(data->key));
    Log::Instance().Info(T(StrId::MsgKeyCopied));
}

void NppS3Plugin::CopyUriToClipboard(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data)
        return;
    std::string uri = "s3://" + data->bucket + "/" + data->key;
    CopyTextToClipboard(Utf8ToWide(uri));
    Log::Instance().Info(T(StrId::MsgKeyCopied));
}

void NppS3Plugin::ShowProperties(HTREEITEM item)
{
    NodeData* data = m_panel.DataOf(item);
    if (!data || data->kind != NodeKind::Object || !m_connected)
        return;

    TransferRequest req;
    req.op = TransferOp::Head;
    req.s3 = m_activeConfig;
    req.bucket = data->bucket;
    req.key = data->key;

    PendingAction action;
    action.kind = ActionKind::PropertiesHead;
    action.bucket = data->bucket;
    action.key = data->key;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::CancelTransfer(unsigned long long id)
{
    if (m_transfers)
        m_transfers->Cancel(id);
}

// -------------------------------------------------------------- save handling

std::wstring NppS3Plugin::PathFromBufferId(uintptr_t bufferId) const
{
    return Utf8ToWide(nplx::host().pathOfBuffer(bufferId));
}

std::wstring NppS3Plugin::CurrentDocPath() const
{
    return Utf8ToWide(nplx::host().currentPath());
}

void NppS3Plugin::HandleFileSaved(uintptr_t bufferId)
{
    std::wstring path = PathFromBufferId(bufferId);
    if (path.empty())
        return;
    const RemoteDocument* doc = m_documents.FindByLocalPath(path);
    if (!doc || !doc->autoUpload)
        return; // ordinary local file — never uploaded

    std::wstring norm = RemoteDocumentManager::NormalizePath(path);
    SaveState& state = m_saveStates[norm];
    if (state.inFlight)
    {
        // A save arrived while the previous upload is still running; rerun
        // once it completes so the final content always wins.
        state.again = true;
        return;
    }
    state.inFlight = true;
    state.again = false;
    StartSaveUpload(path);
}

void NppS3Plugin::StartSaveUpload(const std::wstring& localPath)
{
    const RemoteDocument* doc = m_documents.FindByLocalPath(localPath);
    if (!doc)
    {
        FinishSave(localPath, false);
        return;
    }

    const Profile* p = m_profiles.FindById(doc->profileId);
    if (!p)
    {
        FinishSave(localPath, false);
        return;
    }
    StorageError error;
    S3Config cfg = BuildConfig(*p, &error);
    if (error.kind != ErrorKind::None)
    {
        Log::Instance().Error(DescribeErrorLocalized(error));
        FinishSave(localPath, false);
        return;
    }

    // Conflict detection: compare the remote ETag before overwriting.
    TransferRequest req;
    req.op = TransferOp::Head;
    req.s3 = cfg;
    req.bucket = doc->bucket;
    req.key = doc->key;

    PendingAction action;
    action.kind = ActionKind::HeadForSave;
    action.bucket = doc->bucket;
    action.key = doc->key;
    action.localPath = localPath;
    Enqueue(std::move(req), action);
}

void NppS3Plugin::FinishSave(const std::wstring& localPath, bool restartIfDirty)
{
    std::wstring norm = RemoteDocumentManager::NormalizePath(localPath);
    auto it = m_saveStates.find(norm);
    if (it == m_saveStates.end())
        return;
    bool again = it->second.again;
    it->second.inFlight = false;
    it->second.again = false;
    if (again && restartIfDirty)
    {
        it->second.inFlight = true;
        StartSaveUpload(localPath);
    }
}

// ------------------------------------------------------- transfer completions

void NppS3Plugin::OnTransferEvent(const TransferEvent& ev)
{
    // Worker thread: marshal to the GUI thread.
    auto* copy = new TransferEvent(ev);
    PostUi([this, copy] {
        if (m_started)
            HandleTransferEventUi(copy);
        else
            delete copy;
    });
}

void NppS3Plugin::HandleTransferEventUi(TransferEvent* evPtr)
{
    std::unique_ptr<TransferEvent> ev(evPtr);
    if (!ev)
        return;

    m_panel.UpsertTransfer(*ev);
    if (ev->type != TransferEvent::Type::Finished)
        return;

    auto pendingIt = m_pending.find(ev->id);
    PendingAction action;
    if (pendingIt != m_pending.end())
    {
        action = pendingIt->second;
        m_pending.erase(pendingIt);
    }
    if (action.item && !m_panel.Contains(action.item))
        action.item = nullptr; // NPLX: the node went away (refresh, reconnect) while this ran

    const bool ok = ev->state == TransferState::Completed;
    const bool cancelled = ev->state == TransferState::Cancelled;

    switch (action.kind)
    {
    case ActionKind::ConnectTest:
    {
        const Profile* p = ActiveProfile();
        std::wstring name = p ? Utf8ToWide(p->name) : L"?";
        if (ok)
        {
            m_connected = true;
            m_panel.SetConnectedUi(true);
            Log::Instance().Info(FormatMsg(T(StrId::MsgConnected), name));
            RefreshTree();
        }
        else if (!cancelled)
        {
            m_connected = false;
            m_panel.SetConnectedUi(false);
            UpdateTreeRoot();
            ShowError(ev->error, FormatMsg(T(StrId::MsgConnectFailed),
                                           DescribeErrorLocalized(ev->error)));
        }
        else
        {
            UpdateTreeRoot();
        }
        break;
    }

    case ActionKind::ListBucketsRoot:
        if (ok && ev->result)
        {
            m_panel.ClearPlaceholders(m_panel.RootItem());
            for (const BucketInfo& b : ev->result->buckets)
                m_panel.AddBucket(b.name);
            m_panel.FinishNode(m_panel.RootItem());
        }
        else if (!cancelled)
        {
            m_panel.SetPlaceholder(m_panel.RootItem(), T(StrId::TreeEmpty));
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::ListNode:
        if (!action.item)
            break;
        if (ok && ev->result)
        {
            m_panel.ClearPlaceholders(action.item);
            m_panel.AppendListing(action.item, action.key, ev->result->listing);
            if (ev->result->listing.isTruncated &&
                !ev->result->listing.nextContinuationToken.empty() && action.page < 100)
            {
                StartListing(action.item, action.bucket, action.key,
                             ev->result->listing.nextContinuationToken, action.page + 1);
            }
            else
            {
                m_panel.FinishNode(action.item);
            }
        }
        else
        {
            m_panel.SetNodeLoading(action.item, false);
            m_panel.SetPlaceholder(action.item, T(StrId::TreeEmpty));
            if (!cancelled)
                ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::DownloadOpen:
        if (ok && ev->result)
        {
            const Profile* p = ActiveProfile();
            RemoteDocument doc;
            doc.profileId = p ? p->id : "";
            doc.bucket = action.bucket;
            doc.key = action.key;
            doc.localPath = action.localPath;
            doc.etag = ev->result->metadata.etag;
            doc.lastModified = ev->result->metadata.lastModified;
            doc.autoUpload = p ? p->autoUploadOnSave : true;
            m_documents.Register(doc);
            m_documents.Save();

            Log::Instance().Info(FormatMsg(T(StrId::MsgDownloadDone), Utf8ToWide(action.key)));
            nplx::host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(action.localPath.c_str()));
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::DownloadAs:
        if (ok)
            Log::Instance().Info(FormatMsg(T(StrId::MsgDownloadDone), Utf8ToWide(action.key)));
        else if (!cancelled)
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        break;

    case ActionKind::HeadForSave:
    {
        RemoteDocument* doc = m_documents.FindByLocalPath(action.localPath);
        if (!doc)
        {
            FinishSave(action.localPath, false);
            break;
        }

        bool proceed = false;
        if (ok && ev->result)
        {
            const std::string& remoteEtag = ev->result->metadata.etag;
            if (!doc->etag.empty() && !remoteEtag.empty() && remoteEtag != doc->etag)
            {
                // Remote changed since download.
                ConflictChoice choice = ShowConflictDialog(
                    MainWindow(), Utf8ToWide(doc->key), false);
                if (choice == ConflictChoice::Overwrite)
                {
                    proceed = true;
                }
                else if (choice == ConflictChoice::DownloadRemote)
                {
                    TransferRequest req;
                    req.op = TransferOp::Download;
                    req.s3 = m_activeConfig.secretAccessKey.empty() ? req.s3 : m_activeConfig;
                    // Rebuild config from the document's profile to be safe.
                    if (const Profile* p = m_profiles.FindById(doc->profileId))
                    {
                        StorageError error;
                        req.s3 = BuildConfig(*p, &error);
                    }
                    req.bucket = doc->bucket;
                    req.key = doc->key;
                    req.localPath = doc->localPath;

                    PendingAction a2;
                    a2.kind = ActionKind::SaveConflictDownload;
                    a2.bucket = doc->bucket;
                    a2.key = doc->key;
                    a2.localPath = doc->localPath;
                    Enqueue(std::move(req), a2);
                    FinishSave(action.localPath, false);
                    break;
                }
            }
            else
            {
                proceed = true;
            }
        }
        else if (!ok && ev->error.kind == ErrorKind::NoSuchKey)
        {
            // Remote object vanished; ask before re-creating it.
            ConflictChoice choice = ShowConflictDialog(
                MainWindow(), Utf8ToWide(doc->key), true);
            proceed = choice == ConflictChoice::Overwrite;
        }
        else if (!ok)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }

        if (proceed)
        {
            const Profile* p = m_profiles.FindById(doc->profileId);
            StorageError error;
            S3Config cfg = p ? BuildConfig(*p, &error) : S3Config{};
            if (!p || error.kind != ErrorKind::None)
            {
                if (error.kind != ErrorKind::None)
                    Log::Instance().Error(DescribeErrorLocalized(error));
                FinishSave(action.localPath, false);
                break;
            }
            TransferRequest req;
            req.op = TransferOp::Upload;
            req.s3 = cfg;
            req.bucket = doc->bucket;
            req.key = doc->key;
            req.localPath = doc->localPath;
            req.contentType = MimeTypeForKey(doc->key);

            PendingAction a2;
            a2.kind = ActionKind::UploadSave;
            a2.bucket = doc->bucket;
            a2.key = doc->key;
            a2.localPath = doc->localPath;
            LogUploadResumeHint(doc->bucket, doc->key, true);
            Enqueue(std::move(req), a2);
        }
        else
        {
            FinishSave(action.localPath, false);
        }
        break;
    }

    case ActionKind::UploadSave:
        if (ok && ev->result)
        {
            m_documents.UpdateRemoteState(action.localPath, ev->result->put.etag, "");
            m_documents.Save();
            Log::Instance().Info(FormatMsg(T(StrId::MsgUploadDone), Utf8ToWide(action.key)));
        }
        else
        {
            if (!cancelled)
                ShowError(ev->error, DescribeErrorLocalized(ev->error));
            LogUploadResumeHint(action.bucket, action.key, false);
        }
        FinishSave(action.localPath, true);
        break;

    case ActionKind::SaveConflictDownload:
        if (ok && ev->result)
        {
            m_documents.UpdateRemoteState(action.localPath, ev->result->metadata.etag,
                                          ev->result->metadata.lastModified);
            m_documents.Save();
            // Reload the buffer so the editor shows the fresh remote content.
            nplx::host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(action.localPath.c_str()));
            LRESULT bufferId = nplx::host().npp(NPPM_GETCURRENTBUFFERID, 0, 0);
            if (bufferId)
                nplx::host().npp(NPPM_RELOADBUFFERID, static_cast<WPARAM>(bufferId), FALSE);
            Log::Instance().Info(FormatMsg(T(StrId::MsgDownloadDone), Utf8ToWide(action.key)));
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::UploadManual:
        if (ok)
        {
            Log::Instance().Info(FormatMsg(T(StrId::MsgUploadDone), Utf8ToWide(action.key)));
            RefreshParentOfKey(action.bucket, action.key);
        }
        else
        {
            if (!cancelled)
                ShowError(ev->error, DescribeErrorLocalized(ev->error));
            LogUploadResumeHint(action.bucket, action.key, false);
        }
        break;

    case ActionKind::CreateObject:
        if (ok)
        {
            Log::Instance().Info(FormatMsg(T(StrId::MsgUploadDone), Utf8ToWide(action.key)));
            RefreshParentOfKey(action.bucket, action.key);
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::RenameCopy:
        if (ok)
        {
            // Copy verified — now delete the original.
            TransferRequest req;
            req.op = TransferOp::Delete;
            req.s3 = m_activeConfig;
            req.bucket = action.bucket;
            req.key = action.key;

            PendingAction a2;
            a2.kind = ActionKind::RenameDelete;
            a2.bucket = action.bucket;
            a2.key = action.key;
            a2.dstKey = action.dstKey;
            Enqueue(std::move(req), a2);
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::RenameDelete:
        if (ok)
        {
            Log::Instance().Info(FormatMsg(T(StrId::MsgRenamed), Utf8ToWide(action.dstKey)));
            RefreshParentOfKey(action.bucket, action.dstKey);
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::DeleteOne:
        if (ok)
        {
            Log::Instance().Info(FormatMsg(T(StrId::MsgDeleted), Utf8ToWide(action.key)));
            RefreshParentOfKey(action.bucket, action.key);
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::DeletePrefixPage:
        if (ok && ev->result)
        {
            for (const ObjectInfo& obj : ev->result->listing.objects)
            {
                TransferRequest req;
                req.op = TransferOp::Delete;
                req.s3 = m_activeConfig;
                req.bucket = action.bucket;
                req.key = obj.key;

                PendingAction a2;
                a2.kind = ActionKind::DeletePrefixItem;
                a2.bucket = action.bucket;
                a2.key = obj.key;
                a2.dstKey = action.key; // remembers the prefix for the refresh
                Enqueue(std::move(req), a2);
            }
            if (ev->result->listing.isTruncated &&
                !ev->result->listing.nextContinuationToken.empty())
            {
                TransferRequest req;
                req.op = TransferOp::List;
                req.s3 = m_activeConfig;
                req.bucket = action.bucket;
                req.prefix = action.key;
                req.continuationToken = ev->result->listing.nextContinuationToken;
                req.maxKeys = 1000;
                Enqueue(std::move(req), action);
            }
            else
            {
                Log::Instance().Info(FormatMsg(T(StrId::MsgDeleted), Utf8ToWide(action.key)));
                RefreshParentOfKey(action.bucket, action.key);
            }
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::DeletePrefixItem:
        // Individual deletions log only on failure to avoid log spam.
        if (!ok && !cancelled)
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        break;

    case ActionKind::DownloadPrefixPage:
        if (!action.bulk)
            break;
        if (ok && ev->result)
        {
            for (const ObjectInfo& obj : ev->result->listing.objects)
            {
                // The marker object for the prefix itself is the destination
                // directory, not something below it.
                if (obj.key.size() <= action.key.size())
                    continue;
                // A trailing slash marks a folder; it has no file content, but
                // the directory itself is still worth creating.
                std::wstring relative =
                    CacheManager::RelativePathForKey(obj.key.substr(action.key.size()));
                if (relative.empty())
                    continue;
                std::wstring target = CacheManager::ExtendedPath(action.localPath + L"/" + relative);
                if (!obj.key.empty() && obj.key.back() == '/')
                {
                    CacheManager::EnsureDirectoryTree(target);
                    continue;
                }
                if (!CacheManager::EnsureParentDirs(target))
                {
                    ++action.bulk->failed;
                    continue;
                }

                TransferRequest req;
                req.op = TransferOp::Download;
                req.s3 = m_activeConfig;
                req.bucket = action.bucket;
                req.key = obj.key;
                req.localPath = target;

                PendingAction a2;
                a2.kind = ActionKind::DownloadPrefixItem;
                a2.bucket = action.bucket;
                a2.key = obj.key;
                a2.localPath = target;
                a2.bulk = action.bulk;
                ++action.bulk->pending;
                Enqueue(std::move(req), a2);
            }

            if (ev->result->listing.isTruncated &&
                !ev->result->listing.nextContinuationToken.empty())
            {
                TransferRequest req;
                req.op = TransferOp::List;
                req.s3 = m_activeConfig;
                req.bucket = action.bucket;
                req.prefix = action.key;
                req.continuationToken = ev->result->listing.nextContinuationToken;
                req.maxKeys = 1000;
                Enqueue(std::move(req), action);
            }
            else
            {
                action.bulk->listing = false;
                FinishBulkIfDone(action);
            }
        }
        else
        {
            action.bulk->listing = false;
            if (!cancelled)
                ShowError(ev->error, DescribeErrorLocalized(ev->error));
            FinishBulkIfDone(action);
        }
        break;

    case ActionKind::DownloadPrefixItem:
        if (!action.bulk)
            break;
        if (ok)
            ++action.bulk->done;
        else
        {
            ++action.bulk->failed;
            if (!cancelled)
                Log::Instance().Error(Utf8ToWide(action.key) + L": " + DescribeErrorLocalized(ev->error));
        }
        --action.bulk->pending;
        FinishBulkIfDone(action);
        break;

    case ActionKind::ListIncompleteUploads:
        if (!action.bulk)
            break;
        if (ok && ev->result)
        {
            for (const MultipartUploadInfo& upload : ev->result->uploads)
            {
                if (!action.bulk->claimed.insert(upload.key + "\n" + upload.uploadId).second)
                    continue;

                TransferRequest req;
                req.op = TransferOp::AbortMultipartUpload;
                req.s3 = m_activeConfig;
                req.bucket = action.bucket;
                req.key = upload.key;
                req.uploadId = upload.uploadId;

                PendingAction a2;
                a2.kind = ActionKind::AbortIncompleteUpload;
                a2.bucket = action.bucket;
                a2.key = upload.key;
                a2.dstKey = upload.uploadId;
                a2.bulk = action.bulk;
                ++action.bulk->pending;
                Enqueue(std::move(req), a2);
            }
        }
        else if (!cancelled)
        {
            // Not every provider allows a prefix-wide query; the journal-driven
            // aborts already enqueued still run.
            Log::Instance().Warn(DescribeErrorLocalized(ev->error));
        }
        action.bulk->listing = false;
        FinishBulkIfDone(action);
        break;

    case ActionKind::AbortIncompleteUpload:
        if (!action.bulk)
            break;
        if (ok)
        {
            ++action.bulk->done;
            m_uploadJournal.Remove(IUploadJournal::ScopeFor(m_activeConfig.endpoint,
                                                            m_activeConfig.accessKeyId),
                                   action.bucket, action.key);
        }
        else if (!cancelled)
        {
            ++action.bulk->failed;
            Log::Instance().Error(Utf8ToWide(action.key) + L": " + DescribeErrorLocalized(ev->error));
        }
        --action.bulk->pending;
        FinishBulkIfDone(action);
        break;

    case ActionKind::PropertiesHead:
        if (ok && ev->result)
        {
            const ObjectMetadata& md = ev->result->metadata;
            std::wstring body = Utf8ToWide(action.key) + L"\n\n";
            body += std::wstring(T(StrId::PropSize)) + L": " + std::to_wstring(md.size) + L"\n";
            body += std::wstring(T(StrId::PropLastModified)) + L": " +
                    Utf8ToWide(md.lastModified) + L"\n";
            body += std::wstring(T(StrId::PropETag)) + L": " + Utf8ToWide(md.etag) + L"\n";
            body += std::wstring(T(StrId::PropContentType)) + L": " +
                    Utf8ToWide(md.contentType) + L"\n";
            if (!md.storageClass.empty())
                body += std::wstring(T(StrId::PropStorageClass)) + L": " +
                        Utf8ToWide(md.storageClass) + L"\n";
            if (!md.versionId.empty())
                body += std::wstring(T(StrId::PropVersionId)) + L": " +
                        Utf8ToWide(md.versionId) + L"\n";
            Info(MainWindow(), T(StrId::PropTitle), body.c_str());
        }
        else if (!cancelled)
        {
            ShowError(ev->error, DescribeErrorLocalized(ev->error));
        }
        break;

    case ActionKind::None:
    default:
        break;
    }
}

void NppS3Plugin::LogUploadResumeHint(const std::string& bucket, const std::string& key,
                                      bool starting)
{
    // Matching on bucket+key is enough for a log hint; the resume itself is
    // still scoped to the credentials that started the upload.
    bool resumable = false;
    for (const UploadJournalEntry& entry : m_uploadJournal.Entries())
        if (entry.bucket == bucket && entry.key == key)
            resumable = true;
    if (!resumable)
        return;
    Log::Instance().Info(FormatMsg(
        T(starting ? StrId::MsgUploadResuming : StrId::MsgUploadResumable), Utf8ToWide(key)));
}

void NppS3Plugin::FinishBulkIfDone(const PendingAction& action)
{
    const std::shared_ptr<BulkState>& bulk = action.bulk;
    if (!bulk || bulk->listing || bulk->pending > 0)
        return;

    if (bulk->kind == BulkKind::FolderDownload)
    {
        Log::Instance().Info(FormatMsg(T(StrId::MsgFolderDownloadDone), bulk->label,
                                       bulk->done, bulk->failed));
    }
    else if (bulk->done > 0 || bulk->failed > 0)
    {
        Log::Instance().Info(FormatMsg(T(StrId::MsgAbortUploadsDone), bulk->done));
    }
    else
    {
        Log::Instance().Info(T(StrId::MsgNoIncompleteUploads));
    }
}

void NppS3Plugin::ShowError(const StorageError& e, const std::wstring& contextMsg)
{
    // Errors surface in the log; only credential problems interrupt the user.
    Log::Instance().Error(contextMsg);
    if (e.kind == ErrorKind::InvalidCredentials || e.kind == ErrorKind::AccessDenied)
        Error(MainWindow(), T(StrId::MsgErrorTitle), contextMsg.c_str());
}

} // namespace npps3
