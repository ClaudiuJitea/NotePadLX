// NotePadLX rewrite of ImgTag 2.0.1 by salvom (C#, GPL-3.0), https://sourceforge.net/projects/imgtag/
//
// HTML <img> tags: Insert Image (one tag per chosen image, src relative to the document's folder, with its width
// and height); on a selected <img ... /> tag: Update Image Size (the image's real size), Resize Image (new width and
// height in the tag, keeping the aspect ratio on request, or a resized copy of the image saved under a new name),
// Rename Image (renames the file and the tag's src), Show Image (a window with the image); Image Gallery: a <table> of
// thumbnails linking to the full size images of two folders, in a given number of columns, with an optional link
// class and rel.
//
// NPLX: the tag's attributes are read with quotes respected (upstream splits at every space, so values with spaces
// broke); a src that is a file:// URL or an absolute path is used as it is.

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
constexpr const char* kName = "ImgTag";
const char* const kFilter = "image files (*.jpg *.JPG *.jpeg *.JPEG *.png *.PNG *.gif *.GIF *.bmp *.BMP)";

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
void error(const char* text) { nplx::messageBox("ERROR", text, true); }

QString currentDir()
{
	const QString path = QString::fromStdString(host().currentPath());
	return QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QString();
}

QString relPath(const QString& from, const QString& file)
{
	if (!from.isEmpty())
		return QDir(from).relativeFilePath(file);
	return QUrl::fromLocalFile(file).toString();
}

QString pathOfSrc(const QString& src)
{
	if (src.startsWith(QLatin1String("file:")))
		return QUrl(src).toLocalFile();
	const QString decoded = QUrl::fromPercentEncoding(src.toUtf8());
	if (QDir::isAbsolutePath(decoded))
		return decoded;
	return QDir(currentDir().isEmpty() ? QDir::currentPath() : currentDir()).filePath(decoded);
}

void replaceSel(const QString& text)
{
	const QByteArray utf8 = text.toUtf8();
	host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(utf8.constData()));
}

// HTMLTag: a tag's name and attributes (in their order), and the tag written back as <name a="v" ... />
struct HtmlTag
{
	QString tag;
	QList<QPair<QString, QString>> attrs;
	bool valid = false;

	explicit HtmlTag(QString s)
	{
		s = s.trimmed();
		if (!s.startsWith(QLatin1Char('<')) || !s.endsWith(QLatin1Char('>')))
			return;
		s = s.mid(1, s.size() - 2);
		if (s.endsWith(QLatin1Char('/')))
			s.chop(1);
		static const QRegularExpression name(QStringLiteral("^\\s*([\\w:-]+)"));
		const auto m = name.match(s);
		if (!m.hasMatch())
			return;
		tag = m.captured(1);
		static const QRegularExpression attr(QStringLiteral("([^\\s=\"'/]+)\\s*(?:=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"']+)))?"));
		for (auto it = attr.globalMatch(s, m.capturedEnd(0)); it.hasNext();)
		{
			const auto a = it.next();
			const QString value = a.capturedStart(2) >= 0 ? a.captured(2) : a.capturedStart(3) >= 0 ? a.captured(3) : a.captured(4);
			set(a.captured(1), value);
		}
		valid = true;
	}

	bool is(const char* name) const { return valid && tag.compare(QLatin1String(name), Qt::CaseInsensitive) == 0; }

	QString get(const QString& key) const
	{
		for (const auto& a : attrs)
			if (a.first.compare(key, Qt::CaseInsensitive) == 0)
				return a.second;
		return QString();
	}

	void set(const QString& key, const QString& value)
	{
		for (auto& a : attrs)
			if (a.first.compare(key, Qt::CaseInsensitive) == 0)
			{
				a.second = value;
				return;
			}
		attrs << qMakePair(key, value);
	}

	QString content() const
	{
		QString s = QLatin1Char('<') + tag + QLatin1Char(' ');
		for (const auto& a : attrs)
			s += a.first + QStringLiteral("=\"") + a.second + QStringLiteral("\" ");
		return s + QStringLiteral("/>");
	}
};

QString selectedText()
{
	const std::string s = host().selectedText();
	return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

// the selected <img> tag with a src, or nothing (an error shown)
bool selectedImg(HtmlTag* out)
{
	HtmlTag tag(selectedText());
	if (!tag.valid)
	{
		error("The selected tag is not an img tag valid!");
		return false;
	}
	if (!tag.is("img") || tag.get(QStringLiteral("src")).isEmpty())
		return false;
	*out = tag;
	return true;
}

QSize imageSize(const QString& path)
{
	QImageReader r(path);
	return r.size();
}

void insertImage()
{
	const QString dir = currentDir();
	const QStringList files = QFileDialog::getOpenFileNames(mainWindow(), QString(), dir, QString::fromLatin1(kFilter));
	for (const QString& f : files)
	{
		const QSize size = imageSize(f);
		if (!size.isValid())
			return error("It's impossible to load the selected image!");
		replaceSel(QStringLiteral("<img src=\"%1\" width=\"%2\" height=\"%3\" border=\"0\" alt=\"\" />\n").arg(relPath(dir, f)).arg(size.width()).arg(size.height()));
	}
}

void updateImage()
{
	HtmlTag tag(QString{});
	if (!selectedImg(&tag))
		return;
	const QSize size = imageSize(pathOfSrc(tag.get(QStringLiteral("src"))));
	if (!size.isValid())
		return error("It's impossible to load the selected image!");
	tag.set(QStringLiteral("width"), QString::number(size.width()));
	tag.set(QStringLiteral("height"), QString::number(size.height()));
	replaceSel(tag.content());
}

void resizeImage()
{
	HtmlTag tag(QString{});
	if (!selectedImg(&tag))
		return;
	const QString src = tag.get(QStringLiteral("src"));
	const QImage image(pathOfSrc(src));
	if (image.isNull())
		return error("It's impossible to load the selected image!");
	bool ok = false;
	int w = tag.get(QStringLiteral("width")).toInt(&ok);
	if (!ok || w <= 0)
		w = image.width();
	int h = tag.get(QStringLiteral("height")).toInt(&ok);
	if (!ok || h <= 0)
		h = image.height();
	const double aw = static_cast<double>(h) / w, ah = static_cast<double>(w) / h;
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ImgTagResize"));
	dlg.setWindowTitle(QStringLiteral("Resize"));
	auto* layout = new QGridLayout(&dlg);
	layout->addWidget(new QLabel(src, &dlg), 0, 0, 1, 3);
	auto* width = new QSpinBox(&dlg);
	width->setObjectName(QStringLiteral("width"));
	width->setRange(1, 100000);
	width->setValue(w);
	auto* height = new QSpinBox(&dlg);
	height->setObjectName(QStringLiteral("height"));
	height->setRange(1, 100000);
	height->setValue(h);
	auto* calcHeight = new QPushButton(QStringLiteral("Calculate Height"), &dlg);
	calcHeight->setObjectName(QStringLiteral("calculateHeight"));
	auto* calcWidth = new QPushButton(QStringLiteral("Calculate Width"), &dlg);
	calcWidth->setObjectName(QStringLiteral("calculateWidth"));
	QObject::connect(calcHeight, &QPushButton::clicked, &dlg, [=] { height->setValue(static_cast<int>(aw * width->value())); });
	QObject::connect(calcWidth, &QPushButton::clicked, &dlg, [=] { width->setValue(static_cast<int>(ah * height->value())); });
	layout->addWidget(new QLabel(QStringLiteral("Width:"), &dlg), 1, 0);
	layout->addWidget(width, 1, 1);
	layout->addWidget(calcWidth, 1, 2);
	layout->addWidget(new QLabel(QStringLiteral("Height:"), &dlg), 2, 0);
	layout->addWidget(height, 2, 1);
	layout->addWidget(calcHeight, 2, 2);
	auto* html = new QRadioButton(QStringLiteral("Resize the image with HTML"), &dlg);
	html->setObjectName(QStringLiteral("resizeWithHtml"));
	auto* actual = new QRadioButton(QStringLiteral("Resize the image actually"), &dlg);
	actual->setObjectName(QStringLiteral("actuallyResize"));
	html->setChecked(true);
	layout->addWidget(html, 3, 0, 1, 3);
	layout->addWidget(actual, 4, 0, 1, 3);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons, 5, 0, 1, 3);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	const int nw = width->value(), nh = height->value();
	if (actual->isChecked())
	{
		const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Save As..."), currentDir(), QString::fromLatin1(kFilter));
		if (file.isEmpty())
			return;
		if (!image.scaled(nw, nh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).save(file))
			return error("It's impossible to save the image!");
		tag.set(QStringLiteral("src"), relPath(currentDir(), file));
	}
	tag.set(QStringLiteral("width"), QString::number(nw));
	tag.set(QStringLiteral("height"), QString::number(nh));
	replaceSel(tag.content());
}

void renameImage()
{
	HtmlTag tag(QString{});
	if (!selectedImg(&tag))
		return;
	const QString path = pathOfSrc(tag.get(QStringLiteral("src")));
	bool ok = false;
	const QString name = QInputDialog::getText(mainWindow(), QStringLiteral("ImgTag"),
		QStringLiteral("Please, insert the new name for the image \"%1\"").arg(QFileInfo(path).fileName()), QLineEdit::Normal, QString(), &ok);
	if (!ok)
		return;
	if (name.trimmed().isEmpty())
		return error("You have not inserted a valid name!");
	const QString newPath = QFileInfo(path).absoluteDir().filePath(name.trimmed());
	if (!QFile::rename(path, newPath))
		return nplx::messageBox("ERROR", "It's impossible to rename the selected file with the name \"" + name.toStdString() + "\"!", true);
	tag.set(QStringLiteral("src"), relPath(currentDir(), newPath));
	replaceSel(tag.content());
}

void showImage()
{
	HtmlTag tag(QString{});
	if (!selectedImg(&tag))
		return;
	const QString path = pathOfSrc(tag.get(QStringLiteral("src")));
	const QImage image(path);
	if (image.isNull())
		return error("It's impossible to load the selected image!");
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ImgTagShow"));
	dlg.setWindowTitle(QFileInfo(path).fileName());
	auto* layout = new QVBoxLayout(&dlg);
	layout->setContentsMargins(0, 0, 0, 0);
	auto* label = new QLabel(&dlg);
	label->setObjectName(QStringLiteral("image"));
	QSize size = image.size();
	if (size.width() > 600 || size.height() > 600)
		size.scale(600, 600, Qt::KeepAspectRatio);
	label->setPixmap(QPixmap::fromImage(image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
	layout->addWidget(label);
	dlg.exec();
}

QStringList imagesOf(const QString& folder)
{
	QStringList files;
	for (const char* ext : { "*.jpg", "*.jpeg", "*.png", "*.gif", "*.bmp" })
		for (const QString& f : QDir(folder).entryList({ QLatin1String(ext) }, QDir::Files))
			files << QDir(folder).filePath(f);
	files.sort();
	return files;
}

void imageGallery()
{
	const QString dir = currentDir();
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ImgTagGallery"));
	dlg.setWindowTitle(QStringLiteral("Insert Image Gallery"));
	auto* layout = new QVBoxLayout(&dlg);
	auto folderRow = [&](const char* label, const char* id) {
		layout->addWidget(new QLabel(QLatin1String(label), &dlg));
		auto* row = new QHBoxLayout;
		auto* e = new QLineEdit(dir, &dlg);
		e->setObjectName(QLatin1String(id));
		auto* b = new QPushButton(QStringLiteral("..."), &dlg);
		QObject::connect(b, &QPushButton::clicked, &dlg, [&dlg, e] {
			const QString d = QFileDialog::getExistingDirectory(&dlg, QString(), e->text());
			if (!d.isEmpty())
				e->setText(d);
		});
		row->addWidget(e, 1);
		row->addWidget(b);
		layout->addLayout(row);
		return e;
	};
	QLineEdit* thumbs = folderRow("Select Thumbnails Folder", "thumbnails");
	QLineEdit* full = folderRow("Select full size images folder", "fullSizeImages");
	layout->addWidget(new QLabel(QStringLiteral("Thumbnails and full size images must have the same name."), &dlg));
	auto* form = new QFormLayout;
	auto* columns = new QSpinBox(&dlg);
	columns->setObjectName(QStringLiteral("columns"));
	columns->setRange(0, 100);
	columns->setValue(3);
	auto* linkClass = new QLineEdit(&dlg);
	linkClass->setObjectName(QStringLiteral("linkClass"));
	auto* linkRel = new QLineEdit(&dlg);
	linkRel->setObjectName(QStringLiteral("linkRel"));
	form->addRow(QStringLiteral("Columns"), columns);
	form->addRow(QStringLiteral("Link class"), linkClass);
	form->addRow(QStringLiteral("Link rel"), linkRel);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	const QStringList thumbnails = imagesOf(thumbs->text()), images = imagesOf(full->text());
	if (thumbnails.size() != images.size())
		return error("The thumbnails number must be equal to the full size images number!");
	if (thumbnails.isEmpty())
		return error("No images in a selected folder");
	const int cols = columns->value();
	if (cols == 0)
		return error("The columns number must be a valid number!");
	const QString cls = linkClass->text().isEmpty() ? QString() : QStringLiteral("class=\"%1\" ").arg(linkClass->text());
	const QString rel = linkRel->text().isEmpty() ? QString() : QStringLiteral("rel=\"%1\" ").arg(linkRel->text());
	QString content = QStringLiteral("<table border=\"0\">\n");
	int td = 0;
	for (qsizetype i = 0; i < thumbnails.size(); ++i)
	{
		if (++td == 1)
			content += QStringLiteral("<tr>\n");
		const QSize s = imageSize(thumbnails[i]);
		const QString size = QStringLiteral("width=\"%1\" height=\"%2\"").arg(s.isValid() ? QString::number(s.width()) : QString(), s.isValid() ? QString::number(s.height()) : QString());
		const QString img = QStringLiteral("<img src=\"%1\" alt=\"\" %2 border=\"0\" />").arg(relPath(dir, thumbnails[i]), size);
		content += QStringLiteral("<td align=\"center\"><a href=\"%1\" %2%3>%4</a></td>\n").arg(relPath(dir, images[i]), cls, rel, img);
		if (td == cols)
		{
			content += QStringLiteral("</tr>\n");
			td = 0;
		}
		else if (i == thumbnails.size() - 1)
		{
			for (int r = 0; r < cols - td; ++r)
				content += QStringLiteral("<td>&nbsp;</td>\n");
			content += QStringLiteral("</tr>\n");
		}
	}
	content += QStringLiteral("</table>");
	replaceSel(content);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Insert and edit HTML <img> tags and image galleries.\nBy salvom. GNU GPL v3.");
}

FuncItem g_funcs[11];

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		struct Item
		{
			const char* name;
			PFUNCPLUGINCMD f;
			char key;
		};
		const Item items[] = { { "Insert Image", insertImage, 'I' }, { nullptr, nullptr, 0 }, { "Update Image Size", updateImage, 'U' }, { "Resize Image", resizeImage, 'R' },
			{ "Rename Image", renameImage, 'N' }, { nullptr, nullptr, 0 }, { "Show Image", showImage, 'S' }, { nullptr, nullptr, 0 }, { "Image Gallery", imageGallery, 'G' },
			{ nullptr, nullptr, 0 }, { "About", about, 0 } };
		static ShortcutKey keys[11];
		for (int i = 0; i < 11; ++i)
		{
			if (!items[i].name)
				continue;
			nplx::setItemName(g_funcs[i], items[i].name);
			g_funcs[i]._pFunc = items[i].f;
			if (items[i].key)
			{
				keys[i] = ShortcutKey{ false, true, false, static_cast<unsigned char>(items[i].key) };
				g_funcs[i]._pShKey = &keys[i];
			}
		}
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.code == NPPN_TBMODIFICATION)
	{
		static const std::string png = pluginDir() + "/image.png";
		toolbarIconsWithDarkMode tb{ nullptr, png.c_str(), png.c_str() };
		host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[0]._cmdID), reinterpret_cast<LPARAM>(&tb));
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 11, onNotify, onMessage)
