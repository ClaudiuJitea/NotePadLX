#include "plugin/ExportController.h"

#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QMimeData>
#include <QWidget>

#include "core/HtmlExport.h"
#include "core/Strings.h"
#include "plugin/NppApi.h"

#include <filesystem>
#include <fstream>

namespace nmf {
namespace {

std::string SelectionOrAll(HWND scintilla, const std::string& fullText) {
    const auto start = static_cast<ptrdiff_t>(::SendMessage(scintilla, npp::SCI_GETSELECTIONSTART, 0, 0));
    const auto end = static_cast<ptrdiff_t>(::SendMessage(scintilla, npp::SCI_GETSELECTIONEND, 0, 0));
    if (start >= end || start < 0 || static_cast<size_t>(end) > fullText.size()) {
        return fullText;
    }
    return fullText.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}

// NPLX: Qt's clipboard (upstream: "HTML Format" and CF_UNICODETEXT with the Win32 clipboard); the fragment as HTML,
// its source as text
bool SetClipboardPayloads(const std::string& htmlFragment) {
    auto* data = new QMimeData;
    data->setHtml(QString::fromStdString(htmlFragment));
    data->setText(QString::fromStdString(htmlFragment));
    QApplication::clipboard()->setMimeData(data);
    return true;
}

}  // namespace

MarkdownRenderer& ExportController::Renderer() {
    return renderer_;
}

std::wstring ExportController::ExportHtml(HWND scintilla, HWND npp, const std::wstring& documentPath, const std::string& markdownUtf8) {
    if (scintilla == nullptr) {
        return L"Markdown Features: no editor";
    }
    std::filesystem::path defaultPath;
    if (!documentPath.empty()) {
        defaultPath = std::filesystem::path(documentPath).replace_extension(L".html");
    } else {
        defaultPath = L"export.html";
    }

    // NPLX: Qt's save dialog (upstream GetSaveFileName)
    auto* owner = npp ? static_cast<QWidget*>(npp)->window() : nullptr;
    const QString chosen = QFileDialog::getSaveFileName(owner, QStringLiteral("Export HTML"),
        QString::fromStdWString(defaultPath.wstring()), QStringLiteral("HTML files (*.html);;All files (*)"));
    if (chosen.isEmpty()) {
        return L"Markdown Features: export cancelled";
    }
    const std::string fileBuffer = chosen.toStdString();
    try {
        const auto rendered = renderer_.Render(markdownUtf8, documentPath);
        const auto html = RemoveSourcepos(rendered.documentHtml);
        std::ofstream output(fileBuffer, std::ios::binary | std::ios::trunc);
        if (!output) {
            return L"Markdown Features: could not write file";
        }
        output << html;
        return std::wstring(L"Markdown Features: exported ") + chosen.toStdWString();
    } catch (...) {
        return L"Markdown Features: export failed";
    }
}

std::wstring ExportController::CopyAsHtml(HWND scintilla, const std::wstring& documentPath, const std::string& markdownUtf8) {
    if (scintilla == nullptr) {
        return L"Markdown Features: no editor";
    }
    try {
        const auto source = SelectionOrAll(scintilla, markdownUtf8);
        const auto rendered = renderer_.Render(source, documentPath);
        const auto fragment = RemoveSourcepos(rendered.bodyHtml);
        if (!SetClipboardPayloads(fragment)) {
            return L"Markdown Features: clipboard unavailable";
        }
        return L"Markdown Features: HTML copied to clipboard";
    } catch (...) {
        return L"Markdown Features: copy failed";
    }
}

}  // namespace nmf
