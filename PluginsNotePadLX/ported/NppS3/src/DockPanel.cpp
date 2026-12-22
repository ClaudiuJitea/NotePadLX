// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: the Qt panel. Layout and behaviour follow upstream's DockPanel.cpp: the tree takes 55% of the height under
//       the buttons, the transfer list 27%, the log the rest; containers load their children when expanded;
//       double-click (or Enter) opens an object, or connects from the disconnected root; the same context menus.

#include "DockPanel.h"

#include "NppS3Plugin.h"

#include "ui/I18n.h"
#include "util/StringUtil.h"

#include <QComboBox>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSplitter>
#include <QTextCursor>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace npps3 {
namespace {

class NodeItem : public QTreeWidgetItem
{
public:
    NodeData data;
};

QIcon PluginIcon(const char* name)
{
    return QIcon(QString::fromStdString(PluginDir() + "/icons/" + name));
}

std::wstring FormatBytes(uint64_t bytes)
{
    QString s;
    if (bytes >= 1024ull * 1024 * 1024)
        s = QString::asprintf("%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024ull * 1024)
        s = QString::asprintf("%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024));
    else if (bytes >= 1024)
        s = QString::asprintf("%.1f KB", static_cast<double>(bytes) / 1024.0);
    else
        s = QString::number(bytes) + QStringLiteral(" B");
    return W(s);
}

const wchar_t* LocalizedState(TransferState st)
{
    switch (st)
    {
    case TransferState::Pending: return T(StrId::StatePending);
    case TransferState::Running: return T(StrId::StateRunning);
    case TransferState::Completed: return T(StrId::StateCompleted);
    case TransferState::Failed: return T(StrId::StateFailed);
    case TransferState::Cancelled: return T(StrId::StateCancelled);
    }
    return L"?";
}

// continuation lines are indented under the time stamp
std::wstring NormalizeLogText(const std::wstring& text)
{
    std::wstring out;
    out.reserve(text.size() + 8);
    for (size_t i = 0; i < text.size(); ++i)
    {
        const wchar_t c = text[i];
        if (c == L'\r' || c == L'\n')
        {
            if (c == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n')
                ++i;
            out += L"\n    ";
        }
        else if (c == L'\t')
            out += L"    ";
        else
            out.push_back(c);
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'\r' || out.back() == L'\n'))
        out.pop_back();
    return out;
}

std::wstring SingleLine(const std::wstring& text)
{
    std::wstring out = text;
    for (wchar_t& c : out)
        if (c == L'\r' || c == L'\n' || c == L'\t')
            c = L' ';
    return out;
}

const wchar_t* LocalizedOp(TransferOp op)
{
    switch (op)
    {
    case TransferOp::ListBuckets:
    case TransferOp::TestConnection: return T(StrId::OpConnect);
    case TransferOp::List: return T(StrId::OpList);
    case TransferOp::Head: return T(StrId::OpProperties);
    case TransferOp::Download: return T(StrId::OpDownload);
    case TransferOp::Upload: return T(StrId::OpUpload);
    case TransferOp::UploadBytes: return T(StrId::OpCreate);
    case TransferOp::Delete: return T(StrId::OpDelete);
    case TransferOp::Copy: return T(StrId::OpCopy);
    case TransferOp::ListMultipartUploads: return T(StrId::OpListUploads);
    case TransferOp::AbortMultipartUpload: return T(StrId::OpAbortUpload);
    }
    return L"?";
}

NodeItem* NewNode(NodeKind kind, const std::wstring& label, const char* icon, bool expandable)
{
    auto* item = new NodeItem;
    item->data.kind = kind;
    item->setText(0, Q(label));
    if (icon)
        item->setIcon(0, PluginIcon(icon));
    item->setChildIndicatorPolicy(expandable ? QTreeWidgetItem::ShowIndicator
                                             : QTreeWidgetItem::DontShowIndicatorWhenChildless);
    if (kind == NodeKind::Placeholder)
        item->setFlags(Qt::ItemIsEnabled);
    return item;
}

// the panel widget: tells the plugin when its dock is closed
class PanelWidget : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void hideEvent(QHideEvent* e) override
    {
        QWidget::hideEvent(e);
        QTimer::singleShot(0, this, [this] {
            QWidget* w = parentWidget();
            while (w && !qobject_cast<QDockWidget*>(w))
                w = w->parentWidget();
            if (!isVisible() && (!w || w->isHidden()))
                NppS3Plugin::Instance().OnPanelClosedByUser();
        });
    }
};

} // namespace

bool DockPanel::Create()
{
    if (m_widget)
        return true;
    auto& plugin = NppS3Plugin::Instance();

    m_widget = new PanelWidget;
    m_widget->setObjectName(QStringLiteral("NppS3Panel"));
    m_widget->setWindowTitle(Q(T(StrId::PanelTitle)));
    auto* layout = new QVBoxLayout(m_widget);
    layout->setContentsMargins(3, 3, 3, 3);
    layout->setSpacing(3);

    m_profileCombo = new QComboBox;
    m_profileCombo->setObjectName(QStringLiteral("profileCombo"));
    layout->addWidget(m_profileCombo);
    QObject::connect(m_profileCombo, &QComboBox::currentIndexChanged, m_widget, [this](int) {
        if (!m_filling)
            NppS3Plugin::Instance().OnProfileSelectionChanged(SelectedProfileId());
    });

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(3);
    auto makeButton = [&](const char* name, StrId text, const char* icon) {
        auto* b = new QToolButton;
        b->setObjectName(QLatin1String(name));
        b->setText(Q(T(text)));
        b->setIcon(PluginIcon(icon));
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttons->addWidget(b);
        return b;
    };
    m_btnConnect = makeButton("connectButton", StrId::BtnConnect, "connect.png");
    m_btnRefresh = makeButton("refreshButton", StrId::BtnRefresh, "arrow_refresh.png");
    m_btnUpload = makeButton("uploadButton", StrId::BtnUpload, "arrow_up.png");
    m_btnProfiles = makeButton("gearButton", StrId::BtnGear, "cog.png");
    layout->addLayout(buttons);
    QObject::connect(m_btnConnect, &QToolButton::clicked, m_widget, [] { NppS3Plugin::Instance().ConnectActiveProfile(); });
    QObject::connect(m_btnRefresh, &QToolButton::clicked, m_widget, [] { NppS3Plugin::Instance().RefreshTree(); });
    QObject::connect(m_btnUpload, &QToolButton::clicked, m_widget, [] { NppS3Plugin::Instance().CmdUploadCurrent(); });
    QObject::connect(m_btnProfiles, &QToolButton::clicked, m_widget, [this] { ShowGearMenu(); });

    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->setChildrenCollapsible(false);
    m_tree = new QTreeWidget;
    m_tree->setObjectName(QStringLiteral("objectTree"));
    m_tree->setHeaderHidden(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setExpandsOnDoubleClick(true);
    splitter->addWidget(m_tree);
    QObject::connect(m_tree, &QTreeWidget::itemExpanded, m_widget, [this](QTreeWidgetItem* item) {
        NodeData* data = DataOf(item);
        const bool container = data && (data->kind == NodeKind::Bucket || data->kind == NodeKind::Prefix);
        if (container && !data->loaded && !data->loading)
            NppS3Plugin::Instance().RequestChildren(item);
    });
    QObject::connect(m_tree, &QTreeWidget::itemActivated, m_widget, [this](QTreeWidgetItem* item, int) {
        NodeData* data = DataOf(item);
        if (!data)
            return;
        if (data->kind == NodeKind::Object)
            NppS3Plugin::Instance().OpenObject(item);
        else if (data->kind == NodeKind::Root && !m_connected)
            NppS3Plugin::Instance().ConnectActiveProfile();
    });
    QObject::connect(m_tree, &QTreeWidget::customContextMenuRequested, m_widget,
                     [this](const QPoint& pos) { OnTreeContextMenu(pos); });

    m_transfers = new QTreeWidget;
    m_transfers->setObjectName(QStringLiteral("transferList"));
    m_transfers->setRootIsDecorated(false);
    m_transfers->setColumnCount(4);
    m_transfers->setSelectionMode(QAbstractItemView::SingleSelection);
    m_transfers->setContextMenuPolicy(Qt::CustomContextMenu);
    m_transfers->header()->setSectionsClickable(false);
    m_transfers->setColumnWidth(0, 70);
    m_transfers->setColumnWidth(1, 130);
    m_transfers->setColumnWidth(2, 70);
    splitter->addWidget(m_transfers);
    QObject::connect(m_transfers, &QTreeWidget::customContextMenuRequested, m_widget,
                     [this](const QPoint& pos) { OnTransfersContextMenu(pos); });

    m_log = new QPlainTextEdit;
    m_log->setObjectName(QStringLiteral("log"));
    m_log->setReadOnly(true);
    m_log->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    splitter->addWidget(m_log);
    splitter->setStretchFactor(0, 55);
    splitter->setStretchFactor(1, 27);
    splitter->setStretchFactor(2, 18);
    splitter->setSizes({ 550, 270, 180 });
    layout->addWidget(splitter, 1);

    Relocalize();
    ReloadProfiles();
    (void)plugin;
    return true;
}

void DockPanel::Destroy()
{
    delete m_widget;
    m_widget = nullptr;
    m_root = nullptr;
}

void DockPanel::OnTreeContextMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!item)
        return;
    m_tree->setCurrentItem(item);
    NodeData* data = DataOf(item);
    if (!data || data->kind == NodeKind::Placeholder)
        return;

    auto& plugin = NppS3Plugin::Instance();
    QMenu menu(m_tree);
    menu.setObjectName(QStringLiteral("NppS3TreeMenu"));
    auto add = [&](StrId id, std::function<void()> fn) {
        QAction* a = menu.addAction(Q(T(id)));
        QObject::connect(a, &QAction::triggered, &menu, [fn] { fn(); });
    };
    if (data->kind == NodeKind::Root)
    {
        add(m_connected ? StrId::CtxDisconnect : StrId::CtxConnect, [&plugin] { plugin.ConnectActiveProfile(); });
        if (m_connected)
            add(StrId::CtxRefresh, [&plugin, item] { plugin.RefreshNode(item); });
        menu.addSeparator();
        add(StrId::MenuProfiles, [&plugin] { plugin.CmdProfiles(); });
    }
    else if (data->kind == NodeKind::Object)
    {
        add(StrId::CtxOpen, [&plugin, item] { plugin.OpenObject(item); });
        add(StrId::CtxDownloadAs, [&plugin, item] { plugin.DownloadObjectAs(item); });
        menu.addSeparator();
        add(StrId::CtxRename, [&plugin, item] { plugin.RenameObjectAsk(item); });
        add(StrId::CtxCopyKey, [&plugin, item] { plugin.CopyKeyToClipboard(item); });
        add(StrId::CtxCopyUri, [&plugin, item] { plugin.CopyUriToClipboard(item); });
        menu.addSeparator();
        add(StrId::CtxDelete, [&plugin, item] { plugin.DeleteObjectAsk(item); });
        add(StrId::CtxProperties, [&plugin, item] { plugin.ShowProperties(item); });
    }
    else
    {
        add(StrId::CtxNewFile, [&plugin, item] { plugin.NewFileAsk(item); });
        add(StrId::CtxNewFolder, [&plugin, item] { plugin.NewFolderAsk(item); });
        add(StrId::CtxUploadHere, [&plugin, item] { plugin.UploadFileHereAsk(item); });
        add(StrId::CtxDownloadFolder, [&plugin, item] { plugin.DownloadPrefixAsk(item); });
        menu.addSeparator();
        add(StrId::CtxRefresh, [&plugin, item] { plugin.RefreshNode(item); });
        add(StrId::CtxAbortUploads, [&plugin, item] { plugin.AbortIncompleteUploadsAsk(item); });
        if (data->kind == NodeKind::Prefix)
        {
            menu.addSeparator();
            add(StrId::CtxDelete, [&plugin, item] { plugin.DeletePrefixAsk(item); });
        }
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void DockPanel::OnTransfersContextMenu(const QPoint& pos)
{
    QMenu menu(m_transfers);
    menu.setObjectName(QStringLiteral("NppS3TransferMenu"));
    QObject::connect(menu.addAction(Q(T(StrId::CtxCancel))), &QAction::triggered, &menu, [this] {
        if (QTreeWidgetItem* row = m_transfers->currentItem())
            NppS3Plugin::Instance().CancelTransfer(row->data(0, Qt::UserRole).toULongLong());
    });
    QObject::connect(menu.addAction(Q(T(StrId::CtxClearFinished))), &QAction::triggered, &menu,
                     [this] { ClearFinishedTransfers(); });
    menu.exec(m_transfers->viewport()->mapToGlobal(pos));
}

void DockPanel::ShowGearMenu()
{
    // profiles (per connection) and settings (plugin-wide) are separate destinations
    QMenu menu(m_btnProfiles);
    menu.setObjectName(QStringLiteral("NppS3GearMenu"));
    QObject::connect(menu.addAction(Q(T(StrId::MenuProfiles))), &QAction::triggered, &menu,
                     [] { NppS3Plugin::Instance().CmdProfiles(); });
    QObject::connect(menu.addAction(Q(T(StrId::MenuSettings))), &QAction::triggered, &menu,
                     [] { NppS3Plugin::Instance().CmdSettings(); });
    menu.exec(m_btnProfiles->mapToGlobal(QPoint(0, m_btnProfiles->height())));
}

// ------------------------------------------------------------------- tree API

void DockPanel::ClearTree()
{
    m_tree->clear();
    m_root = nullptr;
}

void DockPanel::ResetRoot(const std::wstring& label, bool connected)
{
    m_tree->clear();
    NodeItem* root = NewNode(NodeKind::Root, label, "connect.png", connected);
    root->data.loaded = !connected; // nothing to fetch while disconnected
    m_tree->addTopLevelItem(root);
    m_root = root;
    m_tree->setCurrentItem(root);
}

void DockPanel::SetPlaceholder(HTREEITEM parent, const wchar_t* text)
{
    if (!parent)
        return;
    ClearPlaceholders(parent);
    parent->addChild(NewNode(NodeKind::Placeholder, text, nullptr, false));
    parent->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    parent->setExpanded(true);
}

void DockPanel::ClearPlaceholders(HTREEITEM parent)
{
    if (!parent)
        return;
    for (int i = parent->childCount() - 1; i >= 0; --i)
    {
        NodeData* data = DataOf(parent->child(i));
        if (data && data->kind == NodeKind::Placeholder)
            delete parent->takeChild(i);
    }
}

HTREEITEM DockPanel::AddBucket(const std::string& bucket)
{
    NodeItem* item = NewNode(NodeKind::Bucket, Utf8ToWide(bucket), "database.png", true);
    item->data.bucket = bucket;
    if (m_root)
        m_root->addChild(item);
    else
        m_tree->addTopLevelItem(item);
    return item;
}

void DockPanel::SetNodeLoading(HTREEITEM item, bool loading)
{
    if (NodeData* data = DataOf(item))
        data->loading = loading;
}

void DockPanel::AppendListing(HTREEITEM item, const std::string& parentPrefix, const ListObjectsResult& listing)
{
    NodeData* parent = DataOf(item);
    if (!parent)
        return;
    for (const std::string& prefix : listing.commonPrefixes)
    {
        std::string name = prefix.size() > parentPrefix.size() ? prefix.substr(parentPrefix.size()) : std::string();
        if (!name.empty() && name.back() == '/')
            name.pop_back();
        if (name.empty())
            continue;
        NodeItem* child = NewNode(NodeKind::Prefix, Utf8ToWide(name), "folder.png", true);
        child->data.bucket = parent->bucket;
        child->data.key = prefix;
        item->addChild(child);
    }
    for (const ObjectInfo& obj : listing.objects)
    {
        // the zero-byte folder marker of the prefix itself is not a child
        if (obj.key == parentPrefix || obj.key.size() <= parentPrefix.size())
            continue;
        NodeItem* child = NewNode(NodeKind::Object, Utf8ToWide(obj.key.substr(parentPrefix.size())), "page_white.png", false);
        child->data.bucket = parent->bucket;
        child->data.key = obj.key;
        child->data.size = obj.size;
        child->data.etag = obj.etag;
        child->data.lastModified = obj.lastModified;
        item->addChild(child);
    }
}

void DockPanel::FinishNode(HTREEITEM item)
{
    NodeData* data = DataOf(item);
    if (!data)
        return;
    data->loaded = true;
    data->loading = false;
    ClearPlaceholders(item);
    if (item->childCount() == 0)
    {
        // an empty prefix still reads as a container
        SetPlaceholder(item, T(StrId::TreeEmpty));
        return;
    }
    item->setExpanded(true);
}

void DockPanel::RemoveChildren(HTREEITEM item)
{
    if (!item)
        return;
    qDeleteAll(item->takeChildren());
    if (NodeData* data = DataOf(item))
    {
        data->loaded = false;
        data->loading = false;
    }
}

NodeData* DockPanel::DataOf(HTREEITEM item) const
{
    auto* node = dynamic_cast<NodeItem*>(item);
    return node ? &node->data : nullptr;
}

HTREEITEM DockPanel::SelectedItem() const
{
    return m_tree ? m_tree->currentItem() : nullptr;
}

HTREEITEM DockPanel::ParentOf(HTREEITEM item) const
{
    return item ? item->parent() : nullptr;
}

bool DockPanel::Contains(HTREEITEM item) const
{
    if (!item || !m_tree)
        return false;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if (*it == item)
            return true;
    return false;
}

HTREEITEM DockPanel::FindBucketNode(const std::string& bucket) const
{
    if (!m_root)
        return nullptr;
    for (int i = 0; i < m_root->childCount(); ++i)
    {
        NodeData* data = DataOf(m_root->child(i));
        if (data && data->kind == NodeKind::Bucket && data->bucket == bucket)
            return m_root->child(i);
    }
    return nullptr;
}

HTREEITEM DockPanel::FindChildPrefixNode(HTREEITEM bucketItem, const std::string& prefix) const
{
    if (!bucketItem)
        return nullptr;
    if (prefix.empty())
        return bucketItem;
    for (int i = 0; i < bucketItem->childCount(); ++i)
    {
        QTreeWidgetItem* child = bucketItem->child(i);
        NodeData* data = DataOf(child);
        if (!data || data->kind != NodeKind::Prefix)
            continue;
        if (data->key == prefix)
            return child;
        if (StartsWith(prefix, data->key))
            if (HTREEITEM deeper = FindChildPrefixNode(child, prefix))
                return deeper;
    }
    return nullptr;
}

// -------------------------------------------------------------- transfer list

int DockPanel::TransferRowById(unsigned long long id) const
{
    for (int i = 0; i < m_transfers->topLevelItemCount(); ++i)
        if (m_transfers->topLevelItem(i)->data(0, Qt::UserRole).toULongLong() == id)
            return i;
    return -1;
}

void DockPanel::UpsertTransfer(const TransferEvent& ev)
{
    if (!m_transfers)
        return;
    int row = TransferRowById(ev.id);
    QTreeWidgetItem* item = row >= 0 ? m_transfers->topLevelItem(row) : nullptr;
    if (!item)
    {
        item = new QTreeWidgetItem;
        item->setText(0, Q(LocalizedOp(ev.op)));
        item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(ev.id));
        item->setText(1, Q(SingleLine(ev.label)));
        item->setToolTip(1, Q(ev.label));
        m_transfers->addTopLevelItem(item);
    }

    std::wstring progress;
    if (ev.type == TransferEvent::Type::Progress)
        progress = ev.total > 0 ? std::to_wstring(ev.transferred * 100 / ev.total) + L"%" : FormatBytes(ev.transferred);
    else if (ev.state == TransferState::Completed)
        progress = L"100%";
    if (!progress.empty())
        item->setText(2, Q(progress));

    std::wstring status = LocalizedState(ev.state);
    if (ev.state == TransferState::Failed && !ev.error.s3Code.empty())
        status += L" (" + Utf8ToWide(ev.error.s3Code) + L")";
    item->setText(3, Q(status));
    m_transfers->scrollToItem(item);
}

void DockPanel::ClearFinishedTransfers()
{
    for (int i = m_transfers->topLevelItemCount() - 1; i >= 0; --i)
    {
        const QString s = m_transfers->topLevelItem(i)->text(3);
        if (s == Q(T(StrId::StateCompleted)) || s == Q(T(StrId::StateCancelled)) || s.startsWith(Q(T(StrId::StateFailed))))
            delete m_transfers->takeTopLevelItem(i);
    }
}

// ------------------------------------------------------------------------ log

void DockPanel::AppendLog(LogLevel level, const std::wstring& text)
{
    if (!m_log)
        return;
    std::wstring line = W(QTime::currentTime().toString(QStringLiteral("HH:mm:ss "))) +
                        (level == LogLevel::Error ? L"[!] " : L"") + NormalizeLogText(text);
    // trim the top when the log grows too large
    if (m_log->document()->characterCount() > 64 * 1024)
    {
        QTextCursor c(m_log->document());
        c.movePosition(QTextCursor::Start);
        c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, m_log->document()->characterCount() / 2);
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    }
    m_log->appendPlainText(Q(line));
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
}

// -------------------------------------------------------------------- profile

void DockPanel::ReloadProfiles()
{
    if (!m_profileCombo)
        return;
    auto& mgr = NppS3Plugin::Instance().Profiles();
    m_filling = true;
    m_profileCombo->clear();
    m_profileIds.clear();
    int select = -1;
    for (const Profile& p : mgr.Profiles())
    {
        m_profileCombo->addItem(Q(Utf8ToWide(p.name)));
        if (p.id == mgr.Settings().activeProfileId)
            select = static_cast<int>(m_profileIds.size());
        m_profileIds.push_back(p.id);
    }
    if (select < 0 && !m_profileIds.empty())
        select = 0;
    m_profileCombo->setCurrentIndex(select);
    m_filling = false;
}

std::string DockPanel::SelectedProfileId() const
{
    const int sel = m_profileCombo ? m_profileCombo->currentIndex() : -1;
    if (sel < 0 || sel >= static_cast<int>(m_profileIds.size()))
        return {};
    return m_profileIds[static_cast<size_t>(sel)];
}

void DockPanel::SelectProfile(const std::string& id)
{
    for (size_t i = 0; i < m_profileIds.size(); ++i)
        if (m_profileIds[i] == id)
        {
            m_filling = true;
            m_profileCombo->setCurrentIndex(static_cast<int>(i));
            m_filling = false;
            return;
        }
}

void DockPanel::SetConnectedUi(bool connected)
{
    m_connected = connected;
}

void DockPanel::Relocalize()
{
    if (!m_widget)
        return;
    m_widget->setWindowTitle(Q(T(StrId::PanelTitle)));
    const struct { QToolButton* b; StrId text; StrId tip; } buttons[] = {
        { m_btnConnect, StrId::BtnConnect, StrId::BtnConnect },
        { m_btnRefresh, StrId::BtnRefresh, StrId::BtnRefresh },
        { m_btnUpload, StrId::BtnUpload, StrId::BtnUpload },
        { m_btnProfiles, StrId::BtnProfiles, StrId::BtnGear },
    };
    for (const auto& b : buttons)
    {
        b.b->setText(Q(T(b.text)));
        b.b->setToolTip(Q(T(b.tip)));
    }
    m_transfers->setHeaderLabels({ Q(T(StrId::ColOperation)), Q(T(StrId::ColObject)), Q(T(StrId::ColProgress)),
                                   Q(T(StrId::ColStatus)) });
}

} // namespace npps3
