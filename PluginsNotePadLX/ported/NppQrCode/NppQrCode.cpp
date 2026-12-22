// NotePadLX rewrite of NppQrCode 0.0.0.4 by Vladimir Korobenkov and Robert Di Pardo (Free Pascal, GNU GPL v3).
//
// The selection as a QR code: its text encoding (auto, numeric, alphanumeric, ISO-8859-1, UTF-8 with or without BOM,
// URL encoding, Windows-1251), error correction level, quiet zone and colours chosen; previewed, copied to the
// clipboard or saved as an image (PNG, BMP, JPEG, SVG) at a scale of choice.
//
// NPLX: a rewrite in Qt of upstream's QRFormUnit; the QR codes made by libqrencode (loaded at run time:
// libqrencode.so.4, the "libqrencode4" package) in place of upstream's DelphiZXingQRCode; SVG in place of EMF for the
// vector image; the settings in NppQrCode.ini ([QR_CODE_SETTINGS], upstream's keys). Not taken over: the corner
// thickness and the non-proportional drawing modes.

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStringEncoder>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
const char* const kName = "NppQrCode";
const char* const kSection = "QR_CODE_SETTINGS";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s(kName);
	return s;
}

// libqrencode's API (qrencode.h, ABI 4)
struct QRcode
{
	int version;
	int width;
	unsigned char* data;
};
enum QRecLevel { QR_ECLEVEL_L = 0, QR_ECLEVEL_M, QR_ECLEVEL_Q, QR_ECLEVEL_H };
enum QRencodeMode { QR_MODE_NUL = -1, QR_MODE_NUM = 0, QR_MODE_AN, QR_MODE_8 };
using EncodeString = QRcode* (*)(const char*, int, QRecLevel, QRencodeMode, int);
using EncodeData = QRcode* (*)(int, const unsigned char*, int, QRecLevel);
using EncodeString8bit = QRcode* (*)(const char*, int, QRecLevel);
using Free = void (*)(QRcode*);

struct Lib
{
	EncodeString encodeString = nullptr;
	EncodeData encodeData = nullptr;
	Free free = nullptr;
	bool load()
	{
		if (free)
			return true;
		void* h = ::dlopen("libqrencode.so.4", RTLD_NOW);
		if (!h)
			h = ::dlopen("libqrencode.so", RTLD_NOW);
		if (!h)
			return false;
		encodeString = reinterpret_cast<EncodeString>(::dlsym(h, "QRcode_encodeString"));
		encodeData = reinterpret_cast<EncodeData>(::dlsym(h, "QRcode_encodeData"));
		free = reinterpret_cast<Free>(::dlsym(h, "QRcode_free"));
		return encodeString && encodeData && free;
	}
} g_lib;

// the modules: true is dark
struct Matrix
{
	int width = 0;
	int version = 0;
	std::vector<bool> dark;
	bool at(int x, int y) const { return dark[static_cast<size_t>(y * width + x)]; }
};

enum Encoding { ENC_AUTO, ENC_NUMERIC, ENC_ALPHANUMERIC, ENC_LATIN1, ENC_UTF8, ENC_UTF8_BOM, ENC_URL, ENC_WIN1251 };

// the bytes to encode (upstream TDelphiZXingQRCode's encodings); an empty error is success
QByteArray encodedData(const QString& text, int encoding, QString& error)
{
	switch (encoding)
	{
		case ENC_NUMERIC:
			for (QChar c : text)
				if (!c.isDigit() || c.unicode() > 127)
				{
					error = QStringLiteral("Numeric encoding: digits only");
					return {};
				}
			return text.toLatin1();
		case ENC_ALPHANUMERIC:
		{
			static const QString chars = QStringLiteral("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:");
			for (QChar c : text)
				if (!chars.contains(c))
				{
					error = QStringLiteral("Alphanumeric encoding: digits, upper case letters, space and $%*+-./: only");
					return {};
				}
			return text.toLatin1();
		}
		case ENC_LATIN1:
			return text.toLatin1();
		case ENC_UTF8_BOM:
			return QByteArray("\xEF\xBB\xBF") + text.toUtf8();
		case ENC_URL:
			return QUrl::toPercentEncoding(text);
		case ENC_WIN1251:
		{
			QStringEncoder enc("windows-1251");
			if (!enc.isValid())
			{
				error = QStringLiteral("Windows-1251 is not available");
				return {};
			}
			return enc.encode(text);
		}
		default: return text.toUtf8();
	}
}

bool makeMatrix(const QString& text, int encoding, int level, Matrix& m, QString& error)
{
	if (!g_lib.load())
	{
		error = QStringLiteral("The QR codes are made by libqrencode, which is not installed (package libqrencode4).");
		return false;
	}
	const QByteArray data = encodedData(text, encoding, error);
	if (!error.isEmpty())
		return false;
	QRcode* code = nullptr;
	const auto ec = static_cast<QRecLevel>(level);
	if (encoding == ENC_NUMERIC || encoding == ENC_ALPHANUMERIC || (encoding == ENC_AUTO && !data.contains('\0')))
		// libqrencode picks the numeric and alphanumeric modes itself (its hint: 8 bit or Kanji only)
		code = g_lib.encodeString(data.constData(), 0, ec, QR_MODE_8, 1);
	else
		code = g_lib.encodeData(static_cast<int>(data.size()), reinterpret_cast<const unsigned char*>(data.constData()), 0, ec);
	if (!code)
	{
		error = QStringLiteral("Cannot encode that much text! Try a smaller selection.");
		return false;
	}
	m.width = code->width;
	m.version = code->version;
	m.dark.resize(static_cast<size_t>(code->width * code->width));
	for (size_t i = 0; i < m.dark.size(); ++i)
		m.dark[i] = code->data[i] & 1;
	g_lib.free(code);
	return true;
}

QImage renderQr(const Matrix& m, int quiet, int scale, QColor fg, QColor bg)
{
	const int size = (m.width + 2 * quiet) * scale;
	QImage img(size, size, QImage::Format_RGB32);
	img.fill(bg);
	QPainter p(&img);
	for (int y = 0; y < m.width; ++y)
		for (int x = 0; x < m.width; ++x)
			if (m.at(x, y))
				p.fillRect((x + quiet) * scale, (y + quiet) * scale, scale, scale, fg);
	return img;
}

QByteArray svg(const Matrix& m, int quiet, int scale, QColor fg, QColor bg)
{
	const int size = (m.width + 2 * quiet) * scale;
	QByteArray out = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%1\" "
									"viewBox=\"0 0 %2 %2\" shape-rendering=\"crispEdges\">\n<rect width=\"100%\" height=\"100%\" fill=\"%3\"/>\n<path fill=\"%4\" d=\"")
						 .arg(size).arg(m.width + 2 * quiet).arg(bg.name(), fg.name()).toUtf8();
	for (int y = 0; y < m.width; ++y)
		for (int x = 0; x < m.width; ++x)
			if (m.at(x, y))
				out += QStringLiteral("M%1 %2h1v1h-1z").arg(x + quiet).arg(y + quiet).toUtf8();
	return out + "\"/>\n</svg>\n";
}

// COLORREF in the ini: 0x00BBGGRR, as upstream's TColor
QColor fromColorRef(int c) { return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); }
int toColorRef(QColor c) { return c.red() | (c.green() << 8) | (c.blue() << 16); }

class QrDialog : public QDialog
{
public:
	QString text;
	Matrix matrix;
	QComboBox *encoding, *level;
	QSpinBox *quiet, *scale;
	QPushButton *fgButton, *bgButton;
	QColor fg, bg;
	QLabel *preview, *metrics;
	QPlainTextEdit* encoded;

	explicit QrDialog(const QString& t) : QDialog(mainWindow()), text(t)
	{
		setObjectName(QStringLiteral("NppQrCode"));
		setWindowTitle(QStringLiteral("QR Code"));
		auto* layout = new QHBoxLayout(this);
		auto* form = new QFormLayout;
		encoding = new QComboBox(this);
		encoding->setObjectName(QStringLiteral("encoding"));
		encoding->addItems({ QStringLiteral("Auto"), QStringLiteral("Numeric"), QStringLiteral("Alphanumeric"), QStringLiteral("ISO-8859-1"),
			QStringLiteral("UTF-8 without BOM"), QStringLiteral("UTF-8 with BOM"), QStringLiteral("URL encoding"), QStringLiteral("Windows-1251") });
		encoding->setCurrentIndex(std::clamp(ini().getInt(kSection, "Encoding", 0), 0, 7));
		form->addRow(QStringLiteral("Encoding:"), encoding);
		level = new QComboBox(this);
		level->setObjectName(QStringLiteral("level"));
		level->addItems({ QStringLiteral("L ~7% correction"), QStringLiteral("M ~15% correction"), QStringLiteral("Q ~25% correction"), QStringLiteral("H ~30% correction") });
		level->setCurrentIndex(std::clamp(ini().getInt(kSection, "ErrorCorrectionLevel", 0), 0, 3));
		form->addRow(QStringLiteral("Error correction level:"), level);
		quiet = new QSpinBox(this);
		quiet->setObjectName(QStringLiteral("quietZone"));
		quiet->setRange(0, 100);
		quiet->setValue(ini().getInt(kSection, "QuietZone", 4));
		form->addRow(QStringLiteral("Quiet zone:"), quiet);
		fg = fromColorRef(ini().getInt(kSection, "Foreground", 0x000000));
		bg = fromColorRef(ini().getInt(kSection, "Background", 0xFFFFFF));
		fgButton = colorButton(fg);
		bgButton = colorButton(bg);
		form->addRow(QStringLiteral("Foreground:"), fgButton);
		form->addRow(QStringLiteral("Background:"), bgButton);
		scale = new QSpinBox(this);
		scale->setObjectName(QStringLiteral("scale"));
		scale->setRange(1, 100);
		scale->setValue(ini().getInt(kSection, "ScaleToSave", 10));
		form->addRow(QStringLiteral("Scale to save:"), scale);
		auto* save = new QPushButton(QStringLiteral("Save to file..."), this);
		save->setObjectName(QStringLiteral("save"));
		auto* copy = new QPushButton(QStringLiteral("Copy"), this);
		copy->setObjectName(QStringLiteral("copy"));
		form->addRow(save);
		form->addRow(copy);
		auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
		form->addRow(close);
		layout->addLayout(form);
		auto* tabs = new QTabWidget(this);
		auto* previewPage = new QWidget;
		auto* previewLayout = new QVBoxLayout(previewPage);
		preview = new QLabel(previewPage);
		preview->setObjectName(QStringLiteral("preview"));
		preview->setAlignment(Qt::AlignCenter);
		preview->setMinimumSize(260, 260);
		metrics = new QLabel(previewPage);
		metrics->setObjectName(QStringLiteral("metrics"));
		previewLayout->addWidget(preview, 1);
		previewLayout->addWidget(metrics);
		tabs->addTab(previewPage, QStringLiteral("Preview"));
		encoded = new QPlainTextEdit(this);
		encoded->setObjectName(QStringLiteral("encodedData"));
		encoded->setReadOnly(true);
		tabs->addTab(encoded, QStringLiteral("Encoded data"));
		layout->addWidget(tabs, 1);
		connect(encoding, &QComboBox::currentIndexChanged, this, [this] { remake(); });
		connect(level, &QComboBox::currentIndexChanged, this, [this] { remake(); });
		connect(quiet, &QSpinBox::valueChanged, this, [this] { remake(); });
		connect(save, &QPushButton::clicked, this, [this] { saveToFile(); });
		connect(copy, &QPushButton::clicked, this, [this] {
			if (matrix.width)
				QApplication::clipboard()->setImage(renderQr(matrix, quiet->value(), scale->value(), fg, bg));
		});
		connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
		remake();
	}

	QPushButton* colorButton(QColor& c)
	{
		auto* b = new QPushButton(this);
		auto paint = [b, &c] { b->setStyleSheet(QStringLiteral("background-color: %1").arg(c.name())); };
		paint();
		connect(b, &QPushButton::clicked, this, [this, b, &c, paint] {
			const QColor q = QColorDialog::getColor(c, b);
			if (q.isValid())
			{
				c = q;
				paint();
				remake();
			}
		});
		return b;
	}

	void remake()
	{
		QString error;
		matrix = {};
		if (!makeMatrix(text, encoding->currentIndex(), level->currentIndex(), matrix, error))
		{
			preview->setPixmap(QPixmap());
			preview->setText(error);
			preview->setWordWrap(true);
			metrics->clear();
			encoded->clear();
			return;
		}
		const QImage img = renderQr(matrix, quiet->value(), 1, fg, bg);
		const int side = std::max(preview->width(), 260);
		preview->setPixmap(QPixmap::fromImage(img.scaled(side - side % img.width() + img.width(), side - side % img.width() + img.width(), Qt::KeepAspectRatio, Qt::FastTransformation)));
		metrics->setText(QStringLiteral("Version %1: %2 x %2 modules").arg(matrix.version).arg(matrix.width));
		QString error2;
		encoded->setPlainText(QString::fromLatin1(encodedData(text, encoding->currentIndex(), error2).toHex(' ')));
	}

	void saveToFile()
	{
		if (!matrix.width)
			return;
		const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save QR code"), QString::fromStdString(ini().get(kSection, "LastFile", "qrcode.png")),
			QStringLiteral("PNG image (*.png);;Bitmap (*.bmp);;JPEG image (*.jpg *.jpeg);;SVG image (*.svg)"));
		if (path.isEmpty())
			return;
		writeImage(path);
	}

	bool writeImage(const QString& path)
	{
		ini().set(kSection, "LastFile", path.toStdString());
		if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive))
		{
			QFile f(path);
			return f.open(QIODevice::WriteOnly) && f.write(svg(matrix, quiet->value(), scale->value(), fg, bg)) > 0;
		}
		return renderQr(matrix, quiet->value(), scale->value(), fg, bg).save(path);
	}

	void saveSettings()
	{
		auto& s = ini();
		s.setInt(kSection, "Encoding", encoding->currentIndex());
		s.setInt(kSection, "ErrorCorrectionLevel", level->currentIndex());
		s.setInt(kSection, "QuietZone", quiet->value());
		s.setInt(kSection, "ScaleToSave", scale->value());
		s.setInt(kSection, "Foreground", toColorRef(fg));
		s.setInt(kSection, "Background", toColorRef(bg));
		s.save();
	}
};

// upstream FuncQr: the selection, its trailing white space and NULs left out
void encodeSelection()
{
	QString text = QString::fromStdString(host().selectedText());
	while (!text.isEmpty() && (text.back().isSpace() || text.back() == QChar(0)))
		text.chop(1);
	if (text.isEmpty())
	{
		nplx::messageBox(kName, "Please, select text before using", true);
		return;
	}
	QrDialog dlg(text);
	dlg.exec();
	dlg.saveSettings();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Vladimir Korobenkov, maintained by Robert Di Pardo. GNU GPL v3.\nThe QR codes are made by libqrencode.");
}

FuncItem g_menu[2];

FuncItem* menuItems()
{
	nplx::setItemName(g_menu[0], "&Encode selection to QR code");
	g_menu[0]._pFunc = encodeSelection;
	nplx::setItemName(g_menu[1], "&About");
	g_menu[1]._pFunc = about;
	return g_menu;
}

void onNotify(SCNotification*) {}
LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests: the QR code's modules as rows of '#' and ' ' (no quiet zone); empty on failure
NPLX_PLUGIN_EXPORT const char* nplxQrMatrix(const char* text, int encoding, int level)
{
	static std::string out;
	out.clear();
	Matrix m;
	QString error;
	if (!makeMatrix(QString::fromUtf8(text), encoding, level, m, error))
		return out.c_str();
	for (int y = 0; y < m.width; ++y)
	{
		for (int x = 0; x < m.width; ++x)
			out += m.at(x, y) ? '#' : ' ';
		out += '\n';
	}
	return out.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 2, onNotify, onMessage)
