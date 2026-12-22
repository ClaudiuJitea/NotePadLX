// BigFiles - Open Very Large Files (https://github.com/superolmo/BigFiles), Copyright (C) Claudio Olmi, from the
// Notepad++ plugin template. GNU General Public License version 2 (LICENSE).
//
// NPLX: BigFiles 0.1.3, rewritten for NotePadLX (Linux) on the plugin kit, with upstream's commands, shortcuts,
// configuration (bigfile.conf: [BigFiles] page_size_bytes=100000, BinaryFileType_warnings) and status bar line: "Open
// BigFile" shows a file one page at a time in a new document, the file itself never kept open; Alt+Left / Alt+Right
// change page, Alt+Up / Alt+Down go to the first and last page; ZIP, PDF, executable, video and JPEG files are named
// by their signature. A page boundary never splits a UTF-8 character here (upstream cuts at the byte); the page is not
// marked modified, so closing it asks nothing.

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>

#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 7;
	FuncItem funcItem[nbFunc];
	ShortcutKey AltLeftKey{ false, true, false, VK_LEFT };
	ShortcutKey AltRightKey{ false, true, false, VK_RIGHT };
	ShortcutKey AltUpKey{ false, true, false, VK_UP };
	ShortcutKey AltDownKey{ false, true, false, VK_DOWN };
	constexpr int defaultPageSize = 100000;

	nplx::Settings& conf()
	{
		static nplx::Settings s("bigfile.conf");
		return s;
	}

	int pageSize()
	{
		const int v = conf().getInt("BigFiles", "page_size_bytes", defaultPageSize);
		return v > 0 ? v : defaultPageSize;
	}

	// upstream libmagic_alike
	const char* signatureName(const QByteArray& head)
	{
		struct Sig
		{
			const char* bytes;
			int len;
			const char* name;
		};
		static const Sig sigs[] = {
			{ "\x50\x4B\x03\x04", 4, "ZIP" }, { "\x25\x50\x44\x46\x2D", 5, "PDF" }, { "\x4D\x5A", 2, "Executable" },
			{ "\x00\x00\x00\x18", 4, "Video" }, { "\xFF\xD8\xFF", 3, "JPG Image" },
		};
		for (const Sig& s : sigs)
			if (head.size() >= s.len && head.startsWith(QByteArray(s.bytes, s.len)))
				return s.name;
		return nullptr;
	}

	struct FileTracker
	{
		QString filename;
		UINT_PTR bufferID = 0;
		int pageSize = defaultPageSize;
		qint64 fileSize = 0;
		int pageCurrent = 1, pageMax = 1;
		const char* binaryName = nullptr;
		std::vector<qint64> starts; // the start of each page met so far (UTF-8 aligned)

		bool stats()
		{
			const QFileInfo fi(filename);
			if (!fi.isFile())
				return false;
			fileSize = fi.size();
			pageMax = static_cast<int>(fileSize / pageSize) + 1;
			return true;
		}

		// a page's start, moved back to the start of a UTF-8 character
		qint64 pageStart(QFile& f, int page) const
		{
			qint64 pos = static_cast<qint64>(page - 1) * pageSize;
			if (pos <= 0 || binaryName)
				return std::max<qint64>(0, pos);
			f.seek(std::max<qint64>(0, pos - 3));
			const QByteArray around = f.read(std::min<qint64>(pos, 3) + 1);
			qint64 back = 0;
			for (qint64 i = around.size() - 1; i > 0 && (static_cast<unsigned char>(around[i]) & 0xC0) == 0x80 && back < 3; --i)
				++back;
			return pos - back;
		}

		void updateBuffer()
		{
			stats();
			pageCurrent = std::clamp(pageCurrent, 1, pageMax);
			QFile f(filename);
			if (!f.open(QIODevice::ReadOnly))
			{
				nplx::messageBox("BigFiles Plugin", ("Cannot read \"" + filename + "\".").toStdString(), true);
				return;
			}
			const qint64 start = pageStart(f, pageCurrent);
			const qint64 end = pageCurrent < pageMax ? pageStart(f, pageCurrent + 1) : fileSize;
			f.seek(start);
			const QByteArray page = f.read(std::max<qint64>(0, end - start));
			const nplx::Host& h = nplx::host();
			h.sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(page.constData()));
			if (page.contains('\0'))
			{
				h.sci(SCI_CLEARALL);
				h.sci(SCI_APPENDTEXT, static_cast<WPARAM>(page.size()), reinterpret_cast<LPARAM>(page.constData()));
			}
			h.sci(SCI_EMPTYUNDOBUFFER);
			h.sci(SCI_SETSAVEPOINT);
		}

		qint64 bytesLeft() const
		{
			const qint64 read = static_cast<qint64>(pageSize) * pageCurrent;
			return fileSize > read ? fileSize - read : 0;
		}
	};

	std::vector<FileTracker> ftv;

	void updateStatusBar(const FileTracker& ft)
	{
		const QString msg = QStringLiteral("BigFile Type: %1 - Page: %2 of %3 - Bytes Left: %4 kB - Name: %5")
								.arg(QLatin1String(ft.binaryName ? ft.binaryName : "TEXT"))
								.arg(ft.pageCurrent)
								.arg(ft.pageMax)
								.arg(static_cast<double>(ft.bytesLeft()) / 1024.0, 0, 'f', 2)
								.arg(ft.filename);
		nplx::host().setStatus(msg.toStdString());
	}

	FileTracker* current()
	{
		const UINT_PTR id = static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID));
		for (FileTracker& ft : ftv)
			if (ft.bufferID == id)
				return &ft;
		return nullptr;
	}

	void openBigFile(const QString& filename)
	{
		FileTracker ft;
		ft.filename = filename;
		ft.pageSize = pageSize();
		if (!ft.stats())
			return;
		QFile f(filename);
		if (f.open(QIODevice::ReadOnly))
			ft.binaryName = signatureName(f.read(8));
		const nplx::Host& h = nplx::host();
		h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		ft.bufferID = static_cast<UINT_PTR>(h.npp(NPPM_GETCURRENTBUFFERID));
		ft.updateBuffer();
		updateStatusBar(ft);
		ftv.push_back(ft);
		if (ft.binaryName && conf().getInt("BigFiles", "BinaryFileType_warnings", 1))
			nplx::messageBox("BigFiles Plugin", ft.binaryName);
	}

	void openBigFileDlg()
	{
		const QString file = QFileDialog::getOpenFileName(static_cast<QWidget*>(nplx::host().data()._nppHandle), QStringLiteral("Open BigFile"));
		if (!file.isEmpty())
			openBigFile(file);
	}

	void gotoLine(bool last)
	{
		const nplx::Host& h = nplx::host();
		h.sci(SCI_GOTOLINE, last ? static_cast<WPARAM>(h.sci(SCI_GETLINECOUNT) - 1) : 0);
	}

	void move(int page, bool lastLineIfSame)
	{
		FileTracker* ft = current();
		if (!ft)
			return;
		ft->stats();
		page = std::clamp(page, 1, ft->pageMax);
		if (page == ft->pageCurrent)
		{
			gotoLine(lastLineIfSame);
			return;
		}
		ft->pageCurrent = page;
		ft->updateBuffer();
		updateStatusBar(*ft);
	}

	void move_backward()
	{
		if (FileTracker* ft = current())
			move(ft->pageCurrent - 1, false);
	}
	void move_forward()
	{
		if (FileTracker* ft = current())
			move(ft->pageCurrent + 1, true);
	}
	void move_to_start()
	{
		move(1, false);
		gotoLine(false);
	}
	void move_to_end()
	{
		if (FileTracker* ft = current())
			move(ft->pageMax, true);
	}

	void openConfigFile()
	{
		const std::string path = conf().path();
		if (!QFileInfo::exists(QString::fromStdString(path)))
		{
			conf().setInt("BigFiles", "page_size_bytes", defaultPageSize);
			conf().setInt("BigFiles", "isAdmin_warnings", 1);
			conf().setInt("BigFiles", "BinaryFileType_warnings", 1);
			conf().save();
		}
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
	}

	struct Init
	{
		Init()
		{
			const char* names[nbFunc] = { "Open BigFile", "Backward", "Forward", "Move to Start", "Move to End", "", "Change Config" };
			PFUNCPLUGINCMD actions[nbFunc] = { openBigFileDlg, move_backward, move_forward, move_to_start, move_to_end, nullptr, openConfigFile };
			ShortcutKey* keys[nbFunc] = { nullptr, &AltLeftKey, &AltRightKey, &AltUpKey, &AltDownKey, nullptr, nullptr };
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
				funcItem[i]._pShKey = keys[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_FILESAVED:
				// the config file: read again (upstream: "reloading of updated configuration without restarting")
				if (nplx::host().currentPath() == conf().path())
					conf().load();
				break;
			case NPPN_BUFFERACTIVATED:
				if (FileTracker* ft = current())
					updateStatusBar(*ft);
				break;
			case NPPN_FILECLOSED:
				for (auto it = ftv.begin(); it != ftv.end(); ++it)
					if (it->bufferID == static_cast<UINT_PTR>(n->nmhdr.idFrom))
					{
						ftv.erase(it);
						break;
					}
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("BigFiles", funcItem, nbFunc, notify, message)

// for the tests: open a file without the dialog
NPLX_PLUGIN_EXPORT void nplxBigFilesOpen(const char* path) { openBigFile(QString::fromUtf8(path)); }
