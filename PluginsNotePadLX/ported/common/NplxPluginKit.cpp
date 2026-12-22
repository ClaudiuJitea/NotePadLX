// NotePadLX plugin porting kit. GPL v3 or later.

#include "NplxPluginKit.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QSaveFile>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <cstdlib>
#include <vector>

namespace nplx
{

Host& host()
{
	static Host h;
	return h;
}

LRESULT Host::npp(UINT msg, WPARAM w, LPARAM l) const
{
	return _data._nppSend ? _data._nppSend(_data._nppHandle, msg, w, l) : 0;
}

NppHandle Host::currentView() const
{
	int which = 0;
	npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
	return (which == 1) ? _data._scintillaSecondHandle : _data._scintillaMainHandle;
}

NppHandle Host::otherView() const
{
	return currentView() == _data._scintillaMainHandle ? _data._scintillaSecondHandle : _data._scintillaMainHandle;
}

LRESULT Host::sci(UINT msg, WPARAM w, LPARAM l) const
{
	return sciOn(currentView(), msg, w, l);
}

LRESULT Host::sciOn(NppHandle view, UINT msg, WPARAM w, LPARAM l) const
{
	return (_data._sciSend && view) ? _data._sciSend(view, msg, w, l) : 0;
}

static std::string utf8Getter(const Host& h, UINT msg)
{
	const LRESULT len = h.npp(msg, 0, 0);
	if (len <= 0)
		return {};
	std::vector<char> buf(static_cast<size_t>(len) + 1, '\0');
	h.npp(msg, buf.size(), reinterpret_cast<LPARAM>(buf.data()));
	return std::string(buf.data());
}

std::string Host::currentPath() const
{
	return utf8Getter(*this, NPPM_GETFULLCURRENTPATH_UTF8);
}

std::string Host::pathOfBuffer(UINT_PTR bufferId) const
{
	const LRESULT len = npp(NPPM_GETFULLPATHFROMBUFFERID_UTF8, bufferId, 0);
	if (len <= 0)
		return {};
	std::vector<char> buf(static_cast<size_t>(len) + 1, '\0');
	npp(NPPM_GETFULLPATHFROMBUFFERID_UTF8, bufferId, reinterpret_cast<LPARAM>(buf.data()));
	return std::string(buf.data());
}

std::string Host::pluginsConfigDir() const
{
	return utf8Getter(*this, NPPM_GETPLUGINSCONFIGDIR_UTF8);
}

std::string Host::text() const
{
	const Sci_Position len = sci(SCI_GETLENGTH);
	std::string s(static_cast<size_t>(len) + 1, '\0');
	sci(SCI_GETTEXT, s.size(), reinterpret_cast<LPARAM>(s.data()));
	s.resize(static_cast<size_t>(len));
	return s;
}

std::string Host::selectedText() const
{
	const Sci_Position len = sci(SCI_GETSELTEXT, 0, 0);
	std::string s(static_cast<size_t>(len) + 1, '\0');
	sci(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(s.data()));
	s.resize(std::strlen(s.c_str()));
	return s;
}

std::string Host::textRange(Sci_Position start, Sci_Position end) const
{
	if (end <= start)
		return {};
	std::string s(static_cast<size_t>(end - start) + 1, '\0');
	Sci_TextRangeFull tr{ { start, end }, s.data() };
	sci(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
	s.resize(static_cast<size_t>(end - start));
	return s;
}

std::string Host::lineText(Sci_Position line) const
{
	return textRange(sci(SCI_POSITIONFROMLINE, line), sci(SCI_GETLINEENDPOSITION, line));
}

void Host::setMenuCheck(const FuncItem& item, bool checked) const
{
	npp(NPPM_SETMENUITEMCHECK, item._cmdID, checked);
}

void Host::setStatus(const std::string& text) const
{
	npp(NPPM_SETSTATUSBAR_UTF8, STATUSBAR_DOC_TYPE, reinterpret_cast<LPARAM>(text.c_str()));
}

void post(std::function<void()> fn)
{
	if (QCoreApplication* app = QCoreApplication::instance())
		QTimer::singleShot(0, app, std::move(fn));
	else
		fn();
}

void openUrl(const std::string& url)
{
	const QString s = QString::fromStdString(url);
	QDesktopServices::openUrl(s.startsWith(QLatin1Char('/')) ? QUrl::fromLocalFile(s) : QUrl(s));
}

void messageBox(const std::string& title, const std::string& text, bool warning)
{
	if (warning)
		QMessageBox::warning(QApplication::activeWindow(), QString::fromStdString(title), QString::fromStdString(text));
	else
		QMessageBox::information(QApplication::activeWindow(), QString::fromStdString(title), QString::fromStdString(text));
}

std::string portedName(const char* originalName)
{
	return QString::fromUtf8(originalName ? originalName : "").toLower().toStdString() + "NotePadLX";
}

std::string portUrl(const char* folder)
{
	return std::string("https://github.com/ClaudiuJitea/NotePadLX/tree/main/PluginsNotePadLX/ported/") + (folder ? folder : "");
}

std::string aboutTitle(const PortInfo& info)
{
	return "About " + portedName(info.folder);
}

std::string aboutText(const PortInfo& info, const std::string& extra)
{
	std::string t = portedName(info.folder);
	if (info.version && *info.version)
		t += std::string(" ") + info.version;
	t += "\nA NotePadLX port: " + portUrl(info.folder) + "\n";
	if (!extra.empty())
		t += "\n" + extra + "\n";
	t += std::string("\nBased on ") + (info.name ? info.name : "");
	if (info.author && *info.author)
		t += std::string(" by ") + info.author;
	if (info.upstream && *info.upstream)
		t += std::string("\n") + info.upstream;
	return t;
}

void showAbout(const PortInfo& info, const std::string& extra, void* parent)
{
	auto html = [](const std::string& s) { return QString::fromStdString(s).toHtmlEscaped(); };
	auto link = [&](const std::string& url) { return QStringLiteral("<a href=\"%1\">%1</a>").arg(html(url)); };
	QString body = QStringLiteral("<p><b>%1</b>").arg(html(portedName(info.folder)));
	if (info.version && *info.version)
		body += QStringLiteral(" %1").arg(html(info.version));
	body += QStringLiteral("<br>A NotePadLX port: %1</p>").arg(link(portUrl(info.folder)));
	if (!extra.empty())
		body += QStringLiteral("<p>%1</p>").arg(html(extra).replace(QLatin1Char('\n'), QStringLiteral("<br>")));
	body += QStringLiteral("<p>Based on %1").arg(html(info.name ? info.name : ""));
	if (info.author && *info.author)
		body += QStringLiteral(" by %1").arg(html(info.author));
	if (info.upstream && *info.upstream)
		body += QStringLiteral("<br>%1").arg(link(info.upstream));
	body += QStringLiteral("</p>");

	QWidget* owner = parent ? static_cast<QWidget*>(parent) : QApplication::activeWindow();
	QMessageBox box(owner);
	box.setObjectName(QStringLiteral("NplxAbout"));
	box.setWindowTitle(QString::fromStdString(aboutTitle(info)));
	box.setIcon(QMessageBox::NoIcon);
	box.setTextFormat(Qt::RichText);
	box.setTextInteractionFlags(Qt::TextBrowserInteraction);
	box.setText(body);
	box.setStandardButtons(QMessageBox::Ok);
	if (auto* label = box.findChild<QLabel*>(QStringLiteral("qt_msgbox_label")))
		label->setOpenExternalLinks(true);
	box.exec();
}

bool askYesNo(const std::string& title, const std::string& text)
{
	return QMessageBox::question(QApplication::activeWindow(), QString::fromStdString(title), QString::fromStdString(text))
		== QMessageBox::Yes;
}

Settings::Settings(const std::string& name) : _name(name)
{
	std::string dir = host().pluginsConfigDir();
	if (dir.empty())
	{
		const char* home = std::getenv("HOME");
		dir = std::string(home ? home : ".") + "/.local/share/notepadlx/plugins/Config";
	}
	// "X" and "X.ini" both mean X.ini (QuickText.conf is QuickText.conf.ini)
	const bool hasIni = name.size() > 4 && name.compare(name.size() - 4, 4, ".ini") == 0;
	_path = dir + "/" + name + (hasIni ? "" : ".ini");
	load();
}

void Settings::load()
{
	_values.clear();
	QFile f(QString::fromStdString(_path));
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	QTextStream in(&f);
	std::string section;
	while (!in.atEnd())
	{
		const QString line = in.readLine().trimmed();
		if (line.isEmpty() || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#')))
			continue;
		if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
		{
			section = line.mid(1, line.size() - 2).trimmed().toStdString();
			continue;
		}
		const qsizetype eq = line.indexOf(QLatin1Char('='));
		if (eq > 0)
			_values[section][line.left(eq).trimmed().toStdString()] = line.mid(eq + 1).trimmed().toStdString();
	}
}

bool Settings::save() const
{
	const QString path = QString::fromStdString(_path);
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
		return false;
	QTextStream out(&f);
	for (const auto& [section, keys] : _values)
	{
		out << '[' << QString::fromStdString(section) << "]\n";
		for (const auto& [k, v] : keys)
			out << QString::fromStdString(k) << '=' << QString::fromStdString(v) << '\n';
		out << '\n';
	}
	out.flush();
	return f.commit();
}

std::string Settings::get(const std::string& section, const std::string& key, const std::string& def) const
{
	const auto s = _values.find(section);
	if (s == _values.end())
		return def;
	const auto k = s->second.find(key);
	return k == s->second.end() ? def : k->second;
}

int Settings::getInt(const std::string& section, const std::string& key, int def) const
{
	const std::string v = get(section, key);
	if (v.empty())
		return def;
	char* end = nullptr;
	const long n = std::strtol(v.c_str(), &end, 10);
	return (end && *end == '\0') ? static_cast<int>(n) : def;
}

bool Settings::getBool(const std::string& section, const std::string& key, bool def) const
{
	return getInt(section, key, def ? 1 : 0) != 0;
}

void Settings::set(const std::string& section, const std::string& key, const std::string& value)
{
	_values[section][key] = value;
}

void Settings::removeSection(const std::string& section)
{
	_values.erase(section);
}

bool Settings::hasSection(const std::string& section) const
{
	return _values.count(section) != 0;
}

std::wstring widen(const std::string& utf8)
{
	return QString::fromStdString(utf8).toStdWString();
}

std::string narrow(const std::wstring& wide)
{
	return QString::fromStdWString(wide).toStdString();
}

} // namespace nplx

namespace
{
	constexpr char kSharePrefix[] = "nplxViewportShare.";

	struct ViewportAccess : QAbstractScrollArea
	{
		static QMargins get(QAbstractScrollArea* area)
		{
			QMargins (QAbstractScrollArea::*fn)() const = &ViewportAccess::viewportMargins;
			return (area->*fn)();
		}
		static void set(QAbstractScrollArea* area, const QMargins& m)
		{
			void (QAbstractScrollArea::*fn)(const QMargins&) = &ViewportAccess::setViewportMargins;
			(area->*fn)(m);
		}
	};
}

void nplx::setViewportShare(void* scrollArea, const char* owner, int left, int right)
{
	auto* area = qobject_cast<QAbstractScrollArea*>(static_cast<QObject*>(scrollArea));
	if (!area)
		return;
	const QByteArray name = QByteArray(kSharePrefix) + owner;
	if (left == 0 && right == 0)
		area->setProperty(name.constData(), QVariant());
	else
		area->setProperty(name.constData(), QPoint(left, right));
	int sumLeft = 0, sumRight = 0;
	for (const QByteArray& n : area->dynamicPropertyNames())
		if (n.startsWith(kSharePrefix))
		{
			const QPoint p = area->property(n.constData()).toPoint();
			sumLeft += p.x();
			sumRight += p.y();
		}
	QMargins m = ViewportAccess::get(area);
	if (m.left() == sumLeft && m.right() == sumRight)
		return;
	m.setLeft(sumLeft);
	m.setRight(sumRight);
	ViewportAccess::set(area, m);
}

int nplx::viewportShareBefore(void* scrollArea, const char* owner, bool right)
{
	auto* area = qobject_cast<QAbstractScrollArea*>(static_cast<QObject*>(scrollArea));
	if (!area)
		return 0;
	const QByteArray mine = QByteArray(kSharePrefix) + owner;
	int sum = 0;
	for (const QByteArray& n : area->dynamicPropertyNames())
		if (n.startsWith(kSharePrefix) && n < mine)
		{
			const QPoint p = area->property(n.constData()).toPoint();
			sum += right ? p.y() : p.x();
		}
	return sum;
}
