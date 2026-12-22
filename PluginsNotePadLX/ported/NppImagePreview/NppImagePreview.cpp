// NppImagePreview (https://github.com/bdgeek), Copyright (c) 2026 Mashkawat Ahsan. MIT License (LICENSE).
//
// NPLX: NppImagePreview 1.0, ported to NotePadLX (Linux). The image path detection (upstream ImageParser: HTML src,
// CSS url(), Markdown images, JS .src, PHP strings, any quoted path, with upstream's patterns and order) and path
// resolution (relative to the document) are upstream's; the popup (thumbnail of at most 240 x 180, the size in pixels
// and bytes) is a Qt window, and the images are read by Qt (PNG, JPEG, GIF, BMP, ICO, SVG; WebP, TIFF and AVIF when
// the Qt image format plugins are installed). Upstream's "Show Image Panel" only said it was disabled; here it is a
// docked panel that shows the image of the caret's line. Upstream's margin markers are left out: the margin they use
// is NotePadLX's bookmark margin.

#include <QApplication>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QRegularExpression>
#include <QUrl>
#include <QDateTime>
#include <QVBoxLayout>

#include <map>
#include <regex>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	enum Cmd { CmdTogglePreview, CmdTogglePanel, CmdClearCache, CmdPreviewCursor, CmdAbout, CmdCount };
	FuncItem funcItem[CmdCount];
	constexpr int THUMB_MAX_WIDTH = 240;
	constexpr int THUMB_MAX_HEIGHT = 180;

	bool g_previewEnabled = false; // upstream starts with the hover preview off

	// ---- upstream ImageParser
	std::string extractPath(const std::string& lineText)
	{
		static const std::string ext = R"(\.(?:png|jpg|jpeg|webp|gif|svg|bmp|ico|avif|tiff|tif))";
		static const std::regex patterns[] = {
			std::regex(R"(src\s*=\s*["']([^"']+)" + ext + R"()["'])", std::regex::icase),
			std::regex(R"(url\s*\(\s*["']?([^"')]+)" + ext + R"()["']?\s*\))", std::regex::icase),
			std::regex(R"(!\[[^\]]*\]\(([^)]+)" + ext + R"()\))", std::regex::icase),
			std::regex(R"(\.src\s*=\s*["']([^"']+)" + ext + R"()["'])", std::regex::icase),
			std::regex(R"((?:echo|print|\$\w+)\s*.*["']([^"']+)" + ext + R"()["'])", std::regex::icase),
			std::regex(R"(["']([^"']+)" + ext + R"()["'])", std::regex::icase),
		};
		std::smatch match;
		try
		{
			for (const std::regex& re : patterns)
				if (std::regex_search(lineText, match, re) && match.size() > 1)
					return match[1].str();
		}
		catch (const std::regex_error&)
		{
		}
		return std::string();
	}

	bool isRemoteUrl(const QString& path)
	{
		return path.startsWith(QLatin1String("http://")) || path.startsWith(QLatin1String("https://")) || path.startsWith(QLatin1String("ftp://"))
			|| path.startsWith(QLatin1String("//"));
	}

	// ---- upstream PathResolver
	QString resolvePath(const QString& rawPath, const QString& currentFile)
	{
		if (rawPath.isEmpty() || isRemoteUrl(rawPath))
			return rawPath;
		QString p = rawPath;
		if (p.startsWith(QLatin1String("file://")))
			p = QUrl(p).toLocalFile();
		if (QDir::isAbsolutePath(p))
			return QDir::cleanPath(p);
		const QFileInfo fi(currentFile);
		if (!fi.isAbsolute())
			return QString();
		return QDir::cleanPath(fi.absolutePath() + QLatin1Char('/') + p);
	}

	QString fileSizeString(qint64 size)
	{
		if (size < 1024)
			return QStringLiteral("%1 B").arg(size);
		if (size < 1024 * 1024)
			return QStringLiteral("%1 KB").arg(size / 1024.0, 0, 'f', 1);
		if (size < 1024LL * 1024 * 1024)
			return QStringLiteral("%1 MB").arg(size / (1024.0 * 1024.0), 0, 'f', 1);
		return QStringLiteral("%1 GB").arg(size / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
	}

	struct ImageInfo
	{
		QString rawPath, resolved, fileName;
		bool exists = false, remote = false;
		QPixmap thumbnail;
		QString dimensions, fileSize, format;
	};

	// ---- upstream ThumbnailCache: by path and modification time
	struct Cached
	{
		QDateTime modified;
		QPixmap thumbnail;
		QSize size;
		QString format;
	};
	std::map<QString, Cached> g_cache;

	ImageInfo describe(const std::string& raw)
	{
		ImageInfo info;
		info.rawPath = QString::fromStdString(raw);
		info.fileName = info.rawPath.section(QRegularExpression(QStringLiteral("[/\\\\]")), -1);
		info.remote = isRemoteUrl(info.rawPath);
		info.resolved = resolvePath(info.rawPath, QString::fromStdString(nplx::host().currentPath()));
		if (info.remote)
		{
			info.dimensions = QStringLiteral("Remote URL");
			info.fileSize = QStringLiteral("Unknown");
			info.format = QStringLiteral("Web Image");
			return info;
		}
		const QFileInfo fi(info.resolved);
		info.exists = !info.resolved.isEmpty() && fi.isFile();
		if (!info.exists)
		{
			info.dimensions = QStringLiteral("File not found / Unsaved buffer");
			info.fileSize = QStringLiteral("N/A");
			info.format = QStringLiteral("Unknown");
			return info;
		}
		auto it = g_cache.find(info.resolved);
		if (it == g_cache.end() || it->second.modified != fi.lastModified())
		{
			Cached c;
			c.modified = fi.lastModified();
			QImageReader reader(info.resolved);
			reader.setAutoTransform(true);
			c.format = QString::fromLatin1(reader.format()).toUpper();
			c.size = reader.size();
			const QImage image = reader.read();
			if (!image.isNull())
			{
				if (!c.size.isValid())
					c.size = image.size();
				c.thumbnail = QPixmap::fromImage(image.width() > THUMB_MAX_WIDTH || image.height() > THUMB_MAX_HEIGHT
						? image.scaled(THUMB_MAX_WIDTH, THUMB_MAX_HEIGHT, Qt::KeepAspectRatio, Qt::SmoothTransformation)
						: image);
			}
			it = g_cache.insert_or_assign(info.resolved, c).first;
		}
		info.thumbnail = it->second.thumbnail;
		info.dimensions = it->second.size.isValid() ? QStringLiteral("%1 x %2 px").arg(it->second.size.width()).arg(it->second.size.height())
													: QStringLiteral("Cannot read this image");
		info.fileSize = fileSizeString(fi.size());
		info.format = it->second.format.isEmpty() ? fi.suffix().toUpper() : it->second.format;
		return info;
	}

	std::string lineText(Sci_Position line)
	{
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_LINELENGTH, static_cast<WPARAM>(line)) > 4096)
			return std::string();
		return h.textRange(h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)));
	}

	// ---- the popup (upstream PopupWindow)
	class Popup : public QWidget
	{
	public:
		Popup() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint)
		{
			setObjectName(QStringLiteral("ImagePreviewPopup"));
			setAttribute(Qt::WA_ShowWithoutActivating);
			setStyleSheet(QStringLiteral("QWidget#ImagePreviewPopup{background:palette(window);border:1px solid palette(mid)}"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(8, 8, 8, 8);
			_image = new QLabel(this);
			_image->setObjectName(QStringLiteral("image"));
			_image->setAlignment(Qt::AlignCenter);
			_name = new QLabel(this);
			_name->setObjectName(QStringLiteral("name"));
			_info = new QLabel(this);
			_info->setObjectName(QStringLiteral("info"));
			for (QLabel* l : { _name, _info })
				l->setAlignment(Qt::AlignCenter);
			layout->addWidget(_image);
			layout->addWidget(_name);
			layout->addWidget(_info);
		}

		void showInfo(const ImageInfo& info, const QPoint& at)
		{
			if (!info.thumbnail.isNull())
				_image->setPixmap(info.thumbnail);
			else
			{
				_image->setPixmap(QPixmap());
				_image->setText(info.exists ? QStringLiteral("Cannot read this image") : QStringLiteral("Image not found"));
			}
			_name->setText(info.fileName);
			_info->setText(info.dimensions + QLatin1Char('\n') + info.fileSize + (info.exists ? QStringLiteral("  ·  ") + info.format : QString()));
			adjustSize();
			// next to the pointer, kept on the screen
			QPoint pos = at + QPoint(16, 16);
			if (const QScreen* screen = QGuiApplication::screenAt(at))
			{
				const QRect r = screen->availableGeometry();
				if (pos.x() + width() > r.right())
					pos.setX(at.x() - width() - 8);
				if (pos.y() + height() > r.bottom())
					pos.setY(at.y() - height() - 8);
			}
			move(pos);
			show();
		}

	private:
		QLabel* _image;
		QLabel* _name;
		QLabel* _info;
	};

	Popup* popup()
	{
		static QPointer<Popup> p;
		if (!p)
			p = new Popup;
		return p;
	}

	// ---- the panel: the image of the caret's line
	class Panel : public QScrollArea
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("ImagePreviewPanel"));
			setWidgetResizable(true);
			auto* box = new QWidget;
			auto* layout = new QVBoxLayout(box);
			image = new QLabel(box);
			image->setObjectName(QStringLiteral("image"));
			image->setAlignment(Qt::AlignCenter);
			info = new QLabel(box);
			info->setObjectName(QStringLiteral("info"));
			info->setAlignment(Qt::AlignCenter);
			info->setWordWrap(true);
			layout->addWidget(image, 1);
			layout->addWidget(info);
			setWidget(box);
		}

		void update(Sci_Position line)
		{
			const std::string raw = extractPath(lineText(line));
			if (raw.empty())
			{
				image->setPixmap(QPixmap());
				image->setText(QStringLiteral("No image path on this line."));
				info->clear();
				_shown.clear();
				return;
			}
			const ImageInfo i = describe(raw);
			if (i.resolved == _shown && !i.resolved.isEmpty())
				return;
			_shown = i.resolved;
			QPixmap full;
			if (i.exists)
			{
				QImageReader reader(i.resolved);
				reader.setAutoTransform(true);
				full = QPixmap::fromImage(reader.read());
			}
			image->setText(full.isNull() ? (i.exists ? QStringLiteral("Cannot read this image") : QStringLiteral("Image not found")) : QString());
			image->setPixmap(full);
			info->setText(i.fileName + QLatin1Char('\n') + i.dimensions + QLatin1Char('\n') + i.fileSize);
		}

		QLabel* image;
		QLabel* info;

	private:
		QString _shown;
	};

	QPointer<Panel> g_panel;
	bool panelVisible() { return g_panel && g_panel->isVisible(); }

	void updatePanel()
	{
		if (panelVisible())
		{
			const nplx::Host& h = nplx::host();
			g_panel->update(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(h.sci(SCI_GETCURRENTPOS))));
		}
	}

	void togglePreview()
	{
		g_previewEnabled = !g_previewEnabled;
		nplx::host().setMenuCheck(funcItem[CmdTogglePreview], g_previewEnabled);
		if (!g_previewEnabled)
			popup()->hide();
	}

	void togglePanel()
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = "Image Preview";
			data.dlgID = CmdTogglePanel;
			data.uMask = DWS_DF_CONT_RIGHT;
			data.pszModuleName = "NppImagePreview.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		const bool show = !panelVisible();
		nplx::host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		nplx::host().setMenuCheck(funcItem[CmdTogglePanel], show);
		updatePanel();
	}

	void clearCache() { g_cache.clear(); }

	void previewAtCursor()
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position caret = h.sci(SCI_GETCURRENTPOS);
		const std::string raw = extractPath(lineText(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(caret))));
		if (raw.empty())
		{
			nplx::messageBox("Image Preview", "No image found. Place the cursor on a line with an image path.");
			return;
		}
		// under the caret, on the screen
		auto* view = reinterpret_cast<QWidget*>(h.currentView());
		const QPoint local(static_cast<int>(h.sci(SCI_POINTXFROMPOSITION, 0, caret)),
			static_cast<int>(h.sci(SCI_POINTYFROMPOSITION, 0, caret) + h.sci(SCI_TEXTHEIGHT, 0)));
		popup()->showInfo(describe(raw), view ? view->mapToGlobal(local) : QCursor::pos());
	}

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Hover over image paths in HTML, CSS, PHP, JS or Markdown files\nto see a thumbnail preview popup (Enable Image Preview).\nUse Preview Image at Cursor to manually trigger the popup,\nor Show Image Panel to follow the caret.\nSupported formats: PNG, JPG, GIF, SVG, BMP, ICO (WebP, AVIF, TIFF with the Qt image format plugins)");
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Enable Image Preview", "Show Image Panel", "Clear Thumbnail Cache", "Preview Image at Cursor", "About" };
			PFUNCPLUGINCMD actions[CmdCount] = { togglePreview, togglePanel, clearCache, previewAtCursor, showAbout };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				h.sciOn(h.data()._scintillaMainHandle, SCI_SETMOUSEDWELLTIME, 400);
				h.sciOn(h.data()._scintillaSecondHandle, SCI_SETMOUSEDWELLTIME, 400);
				break;
			case SCN_DWELLSTART:
				if (g_previewEnabled && n->position >= 0)
				{
					const std::string raw = extractPath(lineText(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(n->position))));
					if (!raw.empty())
						popup()->showInfo(describe(raw), QCursor::pos());
				}
				break;
			case SCN_DWELLEND:
				popup()->hide();
				break;
			case SCN_UPDATEUI:
				if (n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT))
					updatePanel();
				break;
			case NPPN_BUFFERACTIVATED:
				popup()->hide();
				updatePanel();
				break;
			case NPPN_SHUTDOWN:
				delete popup();
				g_panel = nullptr;
				g_cache.clear();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Image Preview", funcItem, CmdCount, notify, message)

// for the tests: the path a line names
NPLX_PLUGIN_EXPORT void nplxImagePreviewExtract(const char* line, std::string* path) { *path = extractPath(line); }
