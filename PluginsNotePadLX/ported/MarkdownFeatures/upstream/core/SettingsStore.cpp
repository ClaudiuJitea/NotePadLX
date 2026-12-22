#include "core/SettingsStore.h"

#include "core/Strings.h"

#include <fstream>
// NPLX: Qt's JSON (upstream nlohmann::json); the file is the same
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

namespace nmf {
namespace {

QString Q(const std::wstring& value) {
    return QString::fromStdWString(value);
}

QJsonObject ToJson(const AppSettings& settings) {
    QJsonArray extensions;
    for (const auto& extension : settings.markdownView.extensions) {
        extensions.append(Q(extension));
    }
    QJsonObject markdown{
        {"defaultMode", Q(ToString(settings.markdownView.defaultMode))},
        {"toggleScope", Q(settings.markdownView.toggleScope)},
        {"refreshMode", Q(settings.markdownView.refreshMode)},
        {"extensions", extensions},
        {"theme", Q(settings.markdownView.theme)},
        {"customCss", Q(settings.markdownView.customCssPath)},
        {"zoom", settings.markdownView.zoom},
    };
    return QJsonObject{
        {"schemaVersion", settings.schemaVersion},
        {"markdownView", markdown},
        {"outline", QJsonObject{{"visible", settings.outline.visible}}},
        {"listEditing", QJsonObject{{"smartEnter", settings.listEditing.smartEnter}}},
        {"tableEditing", QJsonObject{{"smartTab", settings.tableEditing.smartTab}}},
        {"linkTools", QJsonObject{{"pasteUrlAsLink", settings.linkTools.pasteUrlAsLink}}},
    };
}

std::wstring W(const QJsonObject& object, const char* key, const char* fallback) {
    return object.value(QLatin1String(key)).toString(QString::fromUtf8(fallback)).toStdWString();
}

AppSettings FromJson(const QJsonObject& json) {
    AppSettings settings;
    settings.schemaVersion = json.value("schemaVersion").toInt(1);
    const auto markdown = json.value("markdownView").toObject();
    settings.markdownView.defaultMode = DisplayModeFromString(W(markdown, "defaultMode", "raw"));
    settings.markdownView.toggleScope = W(markdown, "toggleScope", "global");
    settings.markdownView.refreshMode = W(markdown, "refreshMode", "onSave");
    settings.markdownView.extensions.clear();
    for (const auto& item : markdown.value("extensions").toArray()) {
        if (item.isString()) {
            auto ext = Trim(item.toString().toStdWString());
            if (!ext.empty()) {
                if (ext.front() != L'.') {
                    ext.insert(ext.begin(), L'.');
                }
                settings.markdownView.extensions.push_back(ToLower(ext));
            }
        }
    }
    if (settings.markdownView.extensions.empty()) {
        settings.markdownView.extensions = {L".md", L".markdown"};
    }
    settings.markdownView.theme = W(markdown, "theme", "auto");
    if (settings.markdownView.theme != L"light" && settings.markdownView.theme != L"dark") {
        settings.markdownView.theme = L"auto";
    }
    settings.markdownView.customCssPath = W(markdown, "customCss", "");
    settings.markdownView.zoom = markdown.value("zoom").toDouble(1.0);
    if (settings.markdownView.zoom < 0.25 || settings.markdownView.zoom > 5.0) {
        settings.markdownView.zoom = 1.0;
    }
    settings.outline.visible = json.value("outline").toObject().value("visible").toBool(false);
    settings.listEditing.smartEnter = json.value("listEditing").toObject().value("smartEnter").toBool(true);
    settings.tableEditing.smartTab = json.value("tableEditing").toObject().value("smartTab").toBool(true);
    settings.linkTools.pasteUrlAsLink = json.value("linkTools").toObject().value("pasteUrlAsLink").toBool(true);
    return settings;
}

}  // namespace

SettingsStore::SettingsStore(std::filesystem::path settingsPath) : settingsPath_(std::move(settingsPath)) {}

const std::filesystem::path& SettingsStore::Path() const {
    return settingsPath_;
}

AppSettings SettingsStore::Load() const {
    if (!std::filesystem::exists(settingsPath_)) {
        return {};
    }

    std::ifstream input(settingsPath_, std::ios::binary);
    if (!input) {
        return {};
    }

    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(bytes));
    if (!document.isObject()) {
        return {};
    }
    return FromJson(document.object());
}

void SettingsStore::Save(const AppSettings& settings) const {
    std::filesystem::create_directories(settingsPath_.parent_path());
    std::ofstream output(settingsPath_, std::ios::binary | std::ios::trunc);
    output << QJsonDocument(ToJson(settings)).toJson(QJsonDocument::Indented).toStdString(); // ends with a new line
}

}  // namespace nmf
