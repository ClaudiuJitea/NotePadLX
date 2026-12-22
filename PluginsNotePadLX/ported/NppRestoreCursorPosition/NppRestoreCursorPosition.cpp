// NppRestoreCursorPosition (https://github.com/RivieraSystems/NppRestoreCursorPosition), Copyright (c) 2026
// RivieraSystems. MIT License (LICENSE).
//
// NPLX: NppRestoreCursorPosition 1.0.0, rewritten for NotePadLX (Linux) on the plugin kit and Qt, with upstream's
// behaviour and files: closing a file on disk that was brought to the front records its caret and first document line
// in <config>/NppRestoreCursorPosition/history.json ({"version": 1, "files": {path: {pos, firstVisibleLine, updatedAt}}},
// at most 2000 files, the oldest dropped; a corrupt file moved to history.json.bak, one from a newer version left
// alone; saves from several instances merged under history.json.lock); opening it again restores them once, the first
// time it comes to the front, if the document is still at its start. Files opened before the editor is ready (the
// session, the command line) are left to the editor. Menu: Save cursor position (settings.json "enabled"), Clear
// history. The menu is in English (upstream: Japanese in a Japanese UI).

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QTimer>

#include <map>
#include <optional>
#include <set>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[2];
	constexpr int kMaxFiles = 2000;
	bool g_enabled = true;
	bool g_ready = false;

	struct Record
	{
		qint64 pos = 0;
		qint64 firstVisibleLine = 0;
		QString updatedAt;
	};

	// what this instance changed since its last save: replayed onto history.json as it is at save time
	std::map<QString, std::optional<Record>> g_pending; // nullopt: removed
	bool g_clearAll = false;
	std::map<QString, Record> g_history;                // as last read, with g_pending applied
	bool g_readOnly = false;                            // written by a newer version

	// the open buffers: their path, last position, and whether they came to the front
	struct BufferState
	{
		QString path;
		qint64 pos = 0;
		qint64 firstVisibleLine = 0;
		bool shown = false;
		bool restorePending = false;
	};
	std::map<UINT_PTR, BufferState> g_buffers;

	QString dir()
	{
		const std::string base = nplx::host().pluginsConfigDir();
		return base.empty() ? QString() : QString::fromStdString(base) + QStringLiteral("/NppRestoreCursorPosition");
	}
	QString historyPath() { return dir() + QStringLiteral("/history.json"); }
	QString settingsPath() { return dir() + QStringLiteral("/settings.json"); }

	QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }

	enum class Parse { Ok, Invalid, UnsupportedVersion, Missing };

	Parse readHistory(std::map<QString, Record>& out)
	{
		out.clear();
		QFile f(historyPath());
		if (!f.exists())
			return Parse::Missing;
		if (!f.open(QIODevice::ReadOnly))
			return Parse::Invalid;
		QJsonParseError err{};
		const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
		if (err.error != QJsonParseError::NoError || !doc.isObject())
			return Parse::Invalid;
		const QJsonObject root = doc.object();
		const int version = root.value(QStringLiteral("version")).toInt(-1);
		if (version > 1)
			return Parse::UnsupportedVersion;
		if (version != 1 || !root.value(QStringLiteral("files")).isObject())
			return Parse::Invalid;
		const QJsonObject files = root.value(QStringLiteral("files")).toObject();
		for (auto it = files.begin(); it != files.end(); ++it)
		{
			const QJsonObject r = it.value().toObject();
			Record rec;
			rec.pos = std::max<qint64>(0, r.value(QStringLiteral("pos")).toInteger());
			rec.firstVisibleLine = std::max<qint64>(0, r.value(QStringLiteral("firstVisibleLine")).toInteger());
			rec.updatedAt = r.value(QStringLiteral("updatedAt")).toString();
			out[it.key()] = rec;
		}
		return Parse::Ok;
	}

	void pruneOldest(std::map<QString, Record>& files)
	{
		while (static_cast<int>(files.size()) > kMaxFiles)
		{
			auto oldest = files.begin();
			for (auto it = files.begin(); it != files.end(); ++it)
				if (it->second.updatedAt < oldest->second.updatedAt)
					oldest = it;
			files.erase(oldest);
		}
	}

	QByteArray serialize(const std::map<QString, Record>& files)
	{
		QJsonObject list;
		for (const auto& [path, r] : files)
			list.insert(path, QJsonObject{ { QStringLiteral("pos"), r.pos }, { QStringLiteral("firstVisibleLine"), r.firstVisibleLine },
								  { QStringLiteral("updatedAt"), r.updatedAt } });
		return QJsonDocument(QJsonObject{ { QStringLiteral("version"), 1 }, { QStringLiteral("files"), list } }).toJson(QJsonDocument::Indented);
	}

	void load()
	{
		if (dir().isEmpty())
			return;
		const Parse p = readHistory(g_history);
		g_readOnly = p == Parse::UnsupportedVersion;
		if (p == Parse::Invalid)
		{
			// kept aside, then made again
			QFile::remove(historyPath() + QStringLiteral(".bak"));
			QFile::rename(historyPath(), historyPath() + QStringLiteral(".bak"));
			g_history.clear();
		}
		QFile s(settingsPath());
		if (s.open(QIODevice::ReadOnly))
		{
			const QJsonObject o = QJsonDocument::fromJson(s.readAll()).object();
			g_enabled = o.value(QStringLiteral("enabled")).toBool(true);
		}
	}

	bool save()
	{
		if (dir().isEmpty() || g_readOnly || (g_pending.empty() && !g_clearAll) || !QDir().mkpath(dir()))
			return false;
		QLockFile lock(historyPath() + QStringLiteral(".lock"));
		lock.setStaleLockTime(10000);
		if (!lock.tryLock(3000))
			return false;
		std::map<QString, Record> onDisk;
		const Parse p = readHistory(onDisk);
		if (p == Parse::UnsupportedVersion)
		{
			g_readOnly = true;
			return false;
		}
		if (g_clearAll)
			onDisk.clear();
		for (const auto& [path, change] : g_pending)
			if (change)
				onDisk[path] = *change;
			else
				onDisk.erase(path);
		pruneOldest(onDisk);
		QSaveFile out(historyPath());
		if (!out.open(QIODevice::WriteOnly))
			return false;
		out.write(serialize(onDisk));
		if (!out.commit())
			return false;
		g_history = onDisk;
		g_pending.clear();
		g_clearAll = false;
		return true;
	}

	void saveSettings()
	{
		if (dir().isEmpty() || !QDir().mkpath(dir()))
			return;
		QSaveFile out(settingsPath());
		if (out.open(QIODevice::WriteOnly))
		{
			out.write(QJsonDocument(QJsonObject{ { QStringLiteral("enabled"), g_enabled } }).toJson(QJsonDocument::Indented));
			out.commit();
		}
	}

	// a file on disk (not "new 1")
	bool isFilesystemPath(const QString& path) { return path.startsWith(QLatin1Char('/')) && QFileInfo(path).isFile(); }

	UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID)); }

	void track(UINT_PTR id)
	{
		const nplx::Host& h = nplx::host();
		BufferState& b = g_buffers[id];
		b.path = QString::fromStdString(h.pathOfBuffer(id));
		b.pos = h.sci(SCI_GETCURRENTPOS);
		b.firstVisibleLine = h.sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(h.sci(SCI_GETFIRSTVISIBLELINE)));
	}

	void restore(UINT_PTR id)
	{
		auto it = g_buffers.find(id);
		if (it == g_buffers.end() || !it->second.restorePending || currentBuffer() != id)
			return;
		it->second.restorePending = false;
		const nplx::Host& h = nplx::host();
		// only a document still at its start: the editor did not place it
		if (!g_enabled || h.sci(SCI_GETCURRENTPOS) != 0 || h.sci(SCI_GETFIRSTVISIBLELINE) != 0)
			return;
		auto rec = g_history.find(it->second.path);
		if (rec == g_history.end())
			return;
		const qint64 length = h.sci(SCI_GETLENGTH);
		qint64 pos = std::min(rec->second.pos, length);
		// the start of the character at that byte (the file may have changed since)
		if (pos > 0 && pos < length)
			pos = h.sci(SCI_POSITIONBEFORE, static_cast<WPARAM>(h.sci(SCI_POSITIONAFTER, static_cast<WPARAM>(pos))));
		const qint64 lines = h.sci(SCI_GETLINECOUNT);
		const qint64 first = std::min(rec->second.firstVisibleLine, std::max<qint64>(0, lines - 1));
		h.sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
		h.sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(h.sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(first))));
		h.sci(SCI_CHOOSECARETX);
		track(id);
	}

	void toggleEnabled()
	{
		g_enabled = !g_enabled;
		nplx::host().setMenuCheck(funcItem[0], g_enabled);
		saveSettings();
	}

	void clearHistory()
	{
		if (!nplx::askYesNo("NppRestoreCursorPosition", "Clear all saved cursor positions?"))
			return;
		g_pending.clear();
		g_history.clear();
		g_clearAll = true;
		save();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Save cursor position");
			funcItem[0]._pFunc = toggleEnabled;
			funcItem[0]._init2Check = true;
			nplx::setItemName(funcItem[1], "Clear history");
			funcItem[1]._pFunc = clearHistory;
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				load();
				h.setMenuCheck(funcItem[0], g_enabled);
				g_ready = true;
				// the session's files and the command line's belong to the editor
				for (auto& [id, b] : g_buffers)
					b.restorePending = false;
				if (currentBuffer())
				{
					g_buffers[currentBuffer()].shown = true;
					track(currentBuffer());
				}
				break;
			case NPPN_FILEOPENED:
			{
				const UINT_PTR id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				BufferState& b = g_buffers[id];
				b.path = QString::fromStdString(h.pathOfBuffer(id));
				b.shown = false;
				b.restorePending = g_ready;
				break;
			}
			case NPPN_BUFFERACTIVATED:
			{
				const UINT_PTR id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				BufferState& b = g_buffers[id];
				b.shown = true;
				track(id);
				if (b.restorePending)
				{
					// after the editor has placed the caret
					QTimer::singleShot(0, [id] { restore(id); });
				}
				break;
			}
			case SCN_UPDATEUI:
				if (g_ready && n->nmhdr.hwndFrom == h.currentView())
				{
					const UINT_PTR id = currentBuffer();
					auto it = g_buffers.find(id);
					if (it != g_buffers.end() && !it->second.restorePending)
						track(id);
				}
				break;
			case NPPN_FILERENAMED:
			{
				auto it = g_buffers.find(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				if (it != g_buffers.end())
					it->second.path = QString::fromStdString(h.pathOfBuffer(it->first));
				break;
			}
			case NPPN_FILEBEFORECLOSE:
			{
				const UINT_PTR id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				auto it = g_buffers.find(id);
				if (it == g_buffers.end())
					break;
				if (id == currentBuffer() && !it->second.restorePending)
					track(id);
				const BufferState b = it->second;
				g_buffers.erase(it);
				if (!g_enabled || !b.shown || !isFilesystemPath(b.path))
					break;
				Record r{ b.pos, b.firstVisibleLine, nowUtc() };
				g_pending[b.path] = r;
				g_history[b.path] = r;
				save();
				break;
			}
			case NPPN_SHUTDOWN:
				save();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppRestoreCursorPosition", funcItem, 2, notify, message)
