// See NplxIcons.h. GPL v3 or later.
#include "NplxIcons.h"

#include "NplxPluginKit.h"
#include "NplxTheme.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QHash>
#include <QIconEngine>
#include <QImageReader>
#include <QPainter>
#include <QPixmap>
#include <QSaveFile>
#include <QStandardPaths>

#include <map>
#include <string>

namespace nplx
{
namespace
{
	struct IconEntry
	{
		const char* name;
		const char* body;
	};
	const IconEntry g_iconSet[] = {
#include "NplxIconSet.inc"
	};

	QByteArray iconTemplate(const QString& name)
	{
		for (const IconEntry& e : g_iconSet)
			if (name == QLatin1String(e.name))
				return QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"@fg\" stroke-width=\"1.75\" "
					"stroke-linecap=\"round\" stroke-linejoin=\"round\">") + e.body + QByteArrayLiteral("</svg>");
		return {};
	}

	const char* const g_tokens[] = { "@fg", "@muted", "@accent", "@danger", "@warn", "@bg" };

	// the colors of the tokens, then the color of a disabled icon
	QStringList themeColors(bool dark)
	{
		return dark ? QStringList { QStringLiteral("#c9d1d9"), QStringLiteral("#8b949e"), QStringLiteral("#60a5fa"), QStringLiteral("#f2555a"), QStringLiteral("#f0b429"),
				QStringLiteral("#16181c"), QStringLiteral("#5c646e") }
			: QStringList { QStringLiteral("#3c4651"), QStringLiteral("#6e7781"), QStringLiteral("#2563eb"), QStringLiteral("#d1242f"), QStringLiteral("#e08a00"),
				QStringLiteral("#ffffff"), QStringLiteral("#a3abb3") };
	}

	// the colors of NotePadLX's own icons (1.7 publishes them on the application, custom dark mode tones included)
	QStringList currentColors()
	{
		const QStringList colors = qApp->property("nplxIconColors").toStringList();
		return colors.size() == 7 ? colors : themeColors(darkTheme());
	}

	QByteArray colored(QByteArray svg, const QStringList& colors, bool disabled)
	{
		for (int i = 0; i < 6; ++i)
			svg.replace(g_tokens[i], colors[disabled && i < 5 ? 6 : i].toLatin1());
		return svg;
	}

	class IconEngine : public QIconEngine
	{
	public:
		explicit IconEngine(const QByteArray& svg) : _svg(svg) {}

		QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1.0); }

		QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override
		{
			const QStringList colors = currentColors();
			if (colors != _colors)
			{
				_colors = colors;
				_drawn.clear();
			}
			const QSize pixels = size * scale;
			const bool disabled = mode == QIcon::Disabled;
			QPixmap& pm = _drawn[{ pixels.width(), pixels.height() * 2 + int(disabled) }];
			if (pm.isNull())
			{
				QByteArray data = colored(_svg, colors, disabled);
				QBuffer buffer(&data);
				buffer.open(QIODevice::ReadOnly);
				QImageReader reader(&buffer, "svg");
				reader.setScaledSize(pixels);
				pm = QPixmap::fromImage(reader.read());
			}
			QPixmap result = pm;
			result.setDevicePixelRatio(scale);
			return result;
		}

		void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
		{
			const int side = qMin(rect.width(), rect.height());
			const QRect square(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2, side, side);
			painter->drawPixmap(square, scaledPixmap(square.size(), mode, state, painter->device() ? painter->device()->devicePixelRatioF() : 1.0));
		}

		QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
		{
			const int side = qMin(size.width(), size.height());
			return { side, side };
		}
		QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override { return { QSize(16, 16), QSize(24, 24), QSize(32, 32), QSize(48, 48) }; }
		QString key() const override { return QStringLiteral("nplx"); }
		QIconEngine* clone() const override { return new IconEngine(_svg); }

	private:
		QByteArray _svg;
		QStringList _colors;
		std::map<std::pair<int, int>, QPixmap> _drawn;
	};

	void writeOnce(const QString& path, const QByteArray& bytes)
	{
		if (QFile::exists(path))
			return;
		QSaveFile f(path);
		if (f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size())
			f.commit();
	}
}

QIcon icon(const QString& name)
{
	const QByteArray svg = iconTemplate(name);
	return svg.isEmpty() ? QIcon() : QIcon(new IconEngine(svg));
}

const char* iconFile(const QString& name, bool dark)
{
	static std::map<std::pair<QString, bool>, std::string> files;
	std::string& file = files[{ name, dark }];
	if (!file.empty())
		return file.c_str();
	const QByteArray svg = iconTemplate(name);
	if (svg.isEmpty())
		return "";
	QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
	if (dir.isEmpty())
		dir = QDir::tempPath() + QStringLiteral("/notepadlx");
	dir += QStringLiteral("/plugin-icons");
	QDir().mkpath(dir);
	// the hash (with a fixed seed): a changed drawing gets a new file
	const QString base = dir + QLatin1Char('/') + name + QLatin1Char('-') + QString::number(qHash(svg, 0), 16);
	writeOnce(base + QStringLiteral(".svgt"), svg);
	const QString path = base + (dark ? QStringLiteral("-dark.svg") : QStringLiteral("-light.svg"));
	writeOnce(path, colored(svg, themeColors(dark), false));
	file = path.toStdString();
	return file.c_str();
}

const char* iconFile(const QString& name)
{
	return iconFile(name, darkTheme());
}

void addToolbarIcon(int cmdID, const QString& name)
{
	const char* light = iconFile(name, false);
	toolbarIconsWithDarkMode icons { nullptr, light, iconFile(name, true) };
	host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(cmdID), reinterpret_cast<LPARAM>(&icons));
}
}
