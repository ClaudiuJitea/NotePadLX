// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: the dockable panel as a QWidget with the API of upstream's Win32 DockPanel: profile combo, the Connect /
//       Refresh / Upload / gear buttons, the object tree (a QTreeWidget, HTREEITEM is a QTreeWidgetItem*), the
//       transfer list and the log. Log lines and transfer events from the workers arrive through PostUi.

#pragma once

#include "S3Qt.h"

#include "storage/S3Types.h"
#include "transfer/TransferManager.h"
#include "util/Log.h"

#include <QWidget>

#include <string>
#include <vector>

class QComboBox;
class QPlainTextEdit;
class QPoint;
class QToolButton;
class QTreeWidget;

namespace npps3 {

// Root is the always-present profile node; it exists even when no profile is
// configured or the session is disconnected, so the tree is never blank.
enum class NodeKind { Root, Bucket, Prefix, Object, Placeholder };

struct NodeData
{
    NodeKind kind = NodeKind::Object;
    std::string bucket;
    std::string key;      // full key for objects, full prefix (with trailing '/') for prefixes
    bool loaded = false;  // children fetched (bucket/prefix)
    bool loading = false;
    uint64_t size = 0;
    std::string etag;
    std::string lastModified;
};

class DockPanel
{
public:
    bool Create();
    void Destroy();
    QWidget* Handle() const { return m_widget; }
    bool IsCreated() const { return m_widget != nullptr; }

    // Tree management (UI thread only).
    void ClearTree();
    void ResetRoot(const std::wstring& label, bool connected);
    HTREEITEM RootItem() const { return m_root; }
    HTREEITEM AddBucket(const std::string& bucket);
    void SetPlaceholder(HTREEITEM parent, const wchar_t* text);
    void ClearPlaceholders(HTREEITEM parent);
    void SetNodeLoading(HTREEITEM item, bool loading);
    void AppendListing(HTREEITEM item, const std::string& parentPrefix, const ListObjectsResult& listing);
    void FinishNode(HTREEITEM item);
    void RemoveChildren(HTREEITEM item);
    NodeData* DataOf(HTREEITEM item) const;
    HTREEITEM SelectedItem() const;
    HTREEITEM ParentOf(HTREEITEM item) const;
    HTREEITEM FindChildPrefixNode(HTREEITEM bucketItem, const std::string& prefix) const;
    HTREEITEM FindBucketNode(const std::string& bucket) const;
    // a node still in the tree (a listing can finish after its node was removed)
    bool Contains(HTREEITEM item) const;

    // Transfer list.
    void UpsertTransfer(const TransferEvent& ev);
    void ClearFinishedTransfers();

    void AppendLog(LogLevel level, const std::wstring& text);

    // Profile combo.
    void ReloadProfiles();
    std::string SelectedProfileId() const;
    void SelectProfile(const std::string& id);

    void SetConnectedUi(bool connected);
    void Relocalize();

private:
    void OnTreeContextMenu(const QPoint& pos);
    void OnTransfersContextMenu(const QPoint& pos);
    void ShowGearMenu();
    int TransferRowById(unsigned long long id) const;

    QWidget* m_widget = nullptr;
    QComboBox* m_profileCombo = nullptr;
    QToolButton* m_btnConnect = nullptr;
    QToolButton* m_btnRefresh = nullptr;
    QToolButton* m_btnUpload = nullptr;
    QToolButton* m_btnProfiles = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTreeWidget* m_transfers = nullptr;
    QPlainTextEdit* m_log = nullptr;
    HTREEITEM m_root = nullptr;
    bool m_connected = false;
    bool m_filling = false; // the combo is being refilled: no selection signal
    std::vector<std::string> m_profileIds; // combo index -> profile id
};

} // namespace npps3
