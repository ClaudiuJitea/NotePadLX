// NotePadLX rewrite of WebEdit 2.9.0.1 by Alexander Iljin, Miguel Febres, Robert Di Pardo and Richard Stockinger
// (C#, Apache-2.0).
//
// Abbreviations expanded and selections wrapped from WebEdit.ini: each [Commands] item a menu command that wraps the
// selection ("<b>|</b>": the selection in place of "|"), in every selection of a multiple selection too; Replace Tag
// (Alt+Enter) the abbreviation at the caret (or the selection) replaced by its [Tags] value, with \n, \t, \i
// (indentation), \c (clipboard), \u (user name), \x (file name), \p (path), \d:"format" (date), \f[file] (a file's or
// an INI section's content), "|" (the caret), escaped with "\\"; an unknown abbreviation offers the similar ones and
// "Add ... to WebEdit.ini"; Recommend Tags (Alt+Shift+Enter) always offers them; Edit Config opens WebEdit.ini.
//
// NPLX: a rewrite in Qt of upstream's Main, Actions, Tags and IniFile; the escape sequences expanded in one pass
// before the text is inserted (upstream: in the document after it), \n with the document's end of line (upstream: a
// line feed), \t without the indentation after it, \u the login name, \d's .NET date format read as Qt's (tt as AP);
// the [Commands] items read when NotePadLX starts (as upstream, which asks for a restart when they change). Not taken
// over: the toolbar icons ([Toolbar]). WebEdit.ini in <plugins config>/WebEdit, made from the default one the first time.

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

#include <array>
#include <functional>
#include <utility>

#include <dlfcn.h>

#include <algorithm>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
constexpr int kMaxKeyLen = 32;
constexpr int kMaxCommands = 64;
constexpr int kImageId = 5001;

QString pluginDir()
{
	Dl_info info{};
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
}

QString iniDirectory() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/WebEdit"); }
QString iniPath() { return iniDirectory() + QStringLiteral("/WebEdit.ini"); }

// upstream LoadConfig: the default WebEdit.ini the first time
void ensureConfig()
{
	if (QFileInfo::exists(iniPath()))
		return;
	QDir().mkpath(iniDirectory());
	QFile src(pluginDir() + QStringLiteral("/WebEdit.ini"));
	QFile dst(iniPath());
	if (src.open(QIODevice::ReadOnly) && dst.open(QIODevice::WriteOnly))
	{
		QByteArray data = src.readAll();
		if (!data.startsWith("\xEF\xBB\xBF"))
			data.prepend("\xEF\xBB\xBF");
		dst.write(data);
	}
}

// upstream IniFile: a key of [A-Za-z0-9 _-&] (any letter or digit) of at most 32 characters, "=", its value
class IniFile
{
public:
	explicit IniFile(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return;
		QString text = QString::fromUtf8(f.readAll());
		if (text.startsWith(QChar(0xFEFF)))
			text.remove(0, 1);
		text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
		_lines = text.split(QLatin1Char('\n'));
	}

	static std::pair<QString, QString> keyValue(const QString& line)
	{
		static const QRegularExpression re(QStringLiteral("^([\\p{L}\\p{N} _\\-&]{1,%1})=").arg(kMaxKeyLen));
		const auto m = re.match(line);
		if (!m.hasMatch())
			return {};
		return { m.captured(1), line.mid(m.capturedEnd()).trimmed() };
	}

	QString get(const QString& section, const QString& key) const
	{
		bool in = false;
		for (const QString& line : _lines)
		{
			if (in && !isComment(line) && line.startsWith(key + QLatin1Char('=')))
				return keyValue(line).second;
			in = (in && !line.startsWith(QLatin1Char('['))) || line.startsWith(QLatin1Char('[') + section + QLatin1Char(']'), Qt::CaseInsensitive);
		}
		return QString();
	}

	QStringList keys(const QString& section) const
	{
		QStringList out;
		bool in = false;
		for (const QString& line : _lines)
		{
			if (in && !isComment(line))
			{
				const QString k = keyValue(line).first;
				if (!k.isEmpty())
					out << k;
			}
			in = (in && !line.startsWith(QLatin1Char('['))) || line.startsWith(QLatin1Char('[') + section + QLatin1Char(']'), Qt::CaseInsensitive);
		}
		return out;
	}

private:
	static bool isComment(const QString& line) { return line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#')); }
	QStringList _lines;
};

QByteArray utf8(const QString& s) { return s.toUtf8(); }

QString range(Sci_Position a, Sci_Position b) { return QString::fromStdString(host().textRange(a, b)); }

QString eol()
{
	switch (host().sci(SCI_GETEOLMODE))
	{
		case SC_EOL_CRLF: return QStringLiteral("\r\n");
		case SC_EOL_CR: return QStringLiteral("\r");
		default: return QStringLiteral("\n");
	}
}

void callTip(const QString& text)
{
	const QByteArray t = utf8(text);
	host().sci(SCI_CALLTIPSHOW, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)), reinterpret_cast<LPARAM>(t.constData()));
}

// .NET custom date format -> Qt's
QString dateFormat(QString f)
{
	f.replace(QStringLiteral("tt"), QStringLiteral("AP"));
	f.replace(QRegularExpression(QStringLiteral("(?<!A)t")), QStringLiteral("A"));
	f.replace(QRegularExpression(QStringLiteral("f{3,}")), QStringLiteral("zzz"));
	f.replace(QRegularExpression(QStringLiteral("f{1,2}")), QStringLiteral("z"));
	return f;
}

// \f[file], \f[file:section], \f[path::section]: a file's lines, or an INI section's values
QString fileContents(const QString& spec)
{
	QString filePath, section;
	for (const QString& splitter : { QStringLiteral("::"), QStringLiteral(":") })
	{
		const QStringList parts = spec.split(splitter);
		QString name = parts.value(0).trimmed();
		section = parts.size() > 1 ? parts.value(1).trimmed() : QString();
		if (name.isEmpty())
			name = QStringLiteral("WebEdit.ini");
		filePath = iniDirectory() + QLatin1Char('/') + name;
		if (!QFileInfo::exists(filePath))
			filePath = name;
		if (QFileInfo::exists(filePath))
			break;
		if (splitter == QLatin1String(":"))
			filePath = spec;
	}
	if (!QFileInfo::exists(filePath) || (section.isEmpty() && QFileInfo(filePath).absoluteFilePath() == QFileInfo(iniPath()).absoluteFilePath()))
		return QString();
	QStringList lines;
	if (!section.isEmpty())
	{
		const IniFile ini(filePath);
		for (const QString& k : ini.keys(section))
			lines << ini.get(section, k);
	}
	else
	{
		QFile f(filePath);
		if (!f.open(QIODevice::ReadOnly))
			return QString();
		lines = QString::fromUtf8(f.readAll()).split(QRegularExpression(QStringLiteral("\r\n|\n|\r")));
	}
	return lines.join(QStringLiteral("\n")).trimmed();
}

// the escape sequences expanded (upstream Tags.Unescape and FindAndReplace)
struct Expansion
{
	QString text;
	int caret = -1;					 // the first unescaped "|" (a tag), or the selection's start (a command)
	int caretEnd = -1;				 // a command: the selection's end
	std::vector<int> indents;		 // the \i positions
};

Expansion expand(const QString& value, const QString& indent, const QString* selection, int depth = 0)
{
	Expansion e;
	QString& out = e.text;
	const QString nl = eol();
	for (int i = 0; i < value.size(); ++i)
	{
		const QChar c = value[i];
		if (c == QLatin1Char('|'))
		{
			if (selection)
			{
				if (e.caret < 0)
					e.caret = static_cast<int>(out.size());
				out += *selection;
				if (e.caretEnd < 0)
					e.caretEnd = static_cast<int>(out.size());
			}
			else if (e.caret < 0)
				e.caret = static_cast<int>(out.size());
			else
				out += c;
			continue;
		}
		if (c != QLatin1Char('\\') || i + 1 >= value.size())
		{
			out += c;
			continue;
		}
		const QChar n = value[i + 1];
		switch (n.unicode())
		{
			case '\\':
				if (i + 2 < value.size() && QStringLiteral("rntcixupdf|").contains(value[i + 2]))
				{
					out += QLatin1Char('\\');
					out += value[i + 2];
					i += 2;
				}
				else
				{
					out += QLatin1Char('\\');
					++i;
				}
				break;
			case 'r':
				if (value.mid(i + 2, 2) == QLatin1String("\\n"))
				{
					out += QStringLiteral("\r\n") + indent;
					i += 3;
				}
				else
				{
					out += QLatin1Char('\r') + indent;
					++i;
				}
				break;
			case 'n': out += nl + indent; ++i; break;
			case 't': out += QLatin1Char('\t'); ++i; break;
			case '|': out += QLatin1Char('|'); ++i; break;
			case 'c': out += QApplication::clipboard()->text(); ++i; break;
			case 'u':
			{
				QString user = qEnvironmentVariable("USER");
				if (user.isEmpty())
					user = qEnvironmentVariable("LOGNAME");
				out += user;
				++i;
				break;
			}
			case 'x': out += QFileInfo(QString::fromStdString(host().currentPath())).fileName(); ++i; break;
			case 'p': out += QString::fromStdString(host().currentPath()); ++i; break;
			case 'i': e.indents.push_back(static_cast<int>(out.size())); ++i; break;
			case 'd':
			{
				static const QRegularExpression re(QStringLiteral("^:([\"'])([^\"']+)\\1"));
				const auto m = re.match(value.mid(i + 2));
				if (m.hasMatch())
				{
					out += QDateTime::currentDateTime().toString(dateFormat(m.captured(2)));
					i += 1 + static_cast<int>(m.capturedLength());
				}
				else
				{
					out += QStringLiteral("\\d");
					++i;
				}
				break;
			}
			case 'f':
			{
				const qsizetype close = value.indexOf(QLatin1Char(']'), i + 3);
				if (value.mid(i + 2, 1) == QLatin1String("[") && close > 0 && depth < 4)
				{
					const QString content = fileContents(value.mid(i + 3, close - i - 3));
					if (!content.isEmpty())
						out += expand(content, indent, nullptr, depth + 1).text.replace(QLatin1Char('|'), QString());
					i = static_cast<int>(close);
				}
				else
				{
					out += QStringLiteral("\\f");
					++i;
				}
				break;
			}
			default:
				out += c;
				out += n;
				++i;
				break;
		}
	}
	return e;
}

// the expansion put in place of the selection; the caret at "|", or at the first \i, or after it
void insertExpansion(const Expansion& e, bool selectRange)
{
	const Sci_Position start = static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONSTART));
	const QByteArray text = utf8(e.text);
	host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.constData()));
	const auto at = [&](int chars) { return start + static_cast<Sci_Position>(utf8(e.text.left(chars)).size()); };
	// the \i: an indentation (SCI_TAB) at each, from the last
	Sci_Position firstIndentEnd = -1;
	Sci_Position shift = 0; // what the indentations before the caret added
	for (auto it = e.indents.rbegin(); it != e.indents.rend(); ++it)
	{
		const Sci_Position p = at(*it);
		const Sci_Position before = static_cast<Sci_Position>(host().sci(SCI_GETLENGTH));
		host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(p));
		host().sci(SCI_TAB);
		const Sci_Position added = static_cast<Sci_Position>(host().sci(SCI_GETLENGTH)) - before;
		if (e.caret >= 0 && *it <= e.caret)
			shift += added;
		firstIndentEnd = p + added; // the last one handled is the first
	}
	if (e.caret >= 0)
	{
		const Sci_Position caret = at(e.caret) + shift;
		if (selectRange && e.caretEnd >= 0)
			host().sci(SCI_SETSEL, static_cast<WPARAM>(caret), at(e.caretEnd) + shift);
		else
			host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(caret));
	}
	else if (firstIndentEnd >= 0)
		host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(firstIndentEnd));
	else
		host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(at(static_cast<int>(e.text.size())) + shift));
}

QString indentText(Sci_Position lineStart, Sci_Position limit)
{
	const auto line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(lineStart));
	const auto indentPos = static_cast<Sci_Position>(host().sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line)));
	return range(lineStart, std::min(indentPos, limit));
}

// upstream Actions.HelpCommands: a command in each selection of a multiple selection, from the last
template<class F> void forEachSelection(F single, F multi)
{
	const auto n = static_cast<int>(host().sci(SCI_GETSELECTIONS));
	if (n <= 1)
		return single();
	host().sci(SCI_BEGINUNDOACTION);
	std::vector<std::pair<Sci_Position, Sci_Position>> ranges;
	for (int i = 0; i < n; ++i)
		ranges.emplace_back(static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONNSTART, static_cast<WPARAM>(i))),
			static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONNEND, static_cast<WPARAM>(i))));
	std::sort(ranges.begin(), ranges.end());
	auto result = ranges;
	for (int i = n - 1; i >= 0; --i)
	{
		host().sci(SCI_SETSEL, static_cast<WPARAM>(ranges[i].first), ranges[i].second);
		const auto before = static_cast<Sci_Position>(host().sci(SCI_GETLENGTH));
		multi();
		const Sci_Position diff = static_cast<Sci_Position>(host().sci(SCI_GETLENGTH)) - before;
		for (int j = n - 1; j > i; --j)
		{
			result[j].first += diff;
			result[j].second += diff;
		}
		result[i] = { static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONSTART)), static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONEND)) };
	}
	host().sci(SCI_CLEARSELECTIONS);
	for (int i = 0; i < n; ++i)
	{
		if (i == 0)
			host().sci(SCI_SETSELECTION, static_cast<WPARAM>(result[i].second), result[i].first);
		else
			host().sci(SCI_ADDSELECTION, static_cast<WPARAM>(result[i].second), result[i].first);
	}
	host().sci(SCI_ENDUNDOACTION);
}

// ------------------------------------------------------------------------------------------------- the commands

QStringList g_commandKeys; // [Commands] as NotePadLX started
QStringList g_commandValues;

// upstream Actions.ExecuteCommand: the selection in place of "|"
void executeCommand(const QString& command)
{
	auto one = [command](bool undo) {
		if (undo)
			host().sci(SCI_BEGINUNDOACTION);
		const QString selected = QString::fromStdString(host().selectedText());
		const auto start = static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONSTART));
		const auto lineStart = static_cast<Sci_Position>(host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(start)))));
		const Expansion e = expand(command, indentText(lineStart, start), &selected);
		insertExpansion(e, true);
		if (undo)
			host().sci(SCI_ENDUNDOACTION);
	};
	std::function<void()> single = [one] { one(true); }, multi = [one] { one(false); };
	forEachSelection(single, multi);
}

bool keysChanged()
{
	ensureConfig();
	const IniFile ini(iniPath());
	if (ini.keys(QStringLiteral("Commands")) == g_commandKeys)
		return false;
	nplx::messageBox("WebEdit", "The [Commands] section and thus the menu configuration has changed.\n\nPlease restart NotePadLX for all changes to take effect.", true);
	return true;
}

void runCommand(int i)
{
	if (i >= g_commandKeys.size() || keysChanged())
		return;
	const IniFile ini(iniPath());
	executeCommand(ini.get(QStringLiteral("Commands"), g_commandKeys[i]));
}

template<int I> void command() { runCommand(I); }
template<int... I> constexpr auto makeCommands(std::integer_sequence<int, I...>) { return std::array<PFUNCPLUGINCMD, sizeof...(I)>{ command<I>... }; }
const auto g_commandFuncs = makeCommands(std::make_integer_sequence<int, kMaxCommands>{});

// ---------------------------------------------------------------------------------------------------- the tags

bool g_acOpened = false;
QString g_acSpecial;
bool g_configDirty = false;

int levenshtein(QString a, QString b)
{
	a = a.toLower();
	b = b.toLower();
	std::vector<int> prev(static_cast<size_t>(b.size()) + 1), cur(prev.size());
	for (size_t j = 0; j < prev.size(); ++j)
		prev[j] = static_cast<int>(j);
	for (int i = 1; i <= a.size(); ++i)
	{
		cur[0] = i;
		for (int j = 1; j <= b.size(); ++j)
			cur[static_cast<size_t>(j)] = std::min({ prev[static_cast<size_t>(j)] + 1, cur[static_cast<size_t>(j - 1)] + 1, prev[static_cast<size_t>(j - 1)] + (a[i - 1] == b[j - 1] ? 0 : 1) });
		std::swap(prev, cur);
	}
	return prev[static_cast<size_t>(b.size())];
}

void showRecommendations(const QString& selected, const IniFile& ini)
{
	int shortest = -1;
	QString closest;
	QStringList similar;
	for (const QString& t : ini.keys(QStringLiteral("Tags")))
	{
		if (t == selected)
		{
			closest = t;
			shortest = 0;
			similar << t;
			continue;
		}
		const int d = levenshtein(selected, t);
		if (d <= std::max(selected.size(), t.size()) / 2)
		{
			if (d < shortest || shortest < 0)
			{
				shortest = d;
				closest = t;
			}
			similar << t;
		}
	}
	const auto sep = host().sci(SCI_AUTOCGETSEPARATOR), typeSep = host().sci(SCI_AUTOCGETTYPESEPARATOR);
	const auto ignoreCase = host().sci(SCI_AUTOCGETIGNORECASE), autoHide = host().sci(SCI_AUTOCGETAUTOHIDE);
	host().sci(SCI_AUTOCSETSEPARATOR, '\n');
	host().sci(SCI_AUTOCSETTYPESEPARATOR, '\r');
	host().sci(SCI_AUTOCSETIGNORECASE, 0);
	host().sci(SCI_AUTOCSETAUTOHIDE, 0);
	g_acOpened = true;
	if (shortest >= 0)
	{
		const bool exact = selected == closest;
		const bool dark = host().npp(NPPM_ISDARKMODEENABLED) != 0;
		const char* fg = dark ? ". c #C8C8C8" : ". c #151515";
		static const char* const search[] = { "   .....    ", " .........  ", "...     ... ", "..       .. ", "..       .. ", "..       .. ", "...     ... ", " .........  ", "   .......  ", "         .. ", "          ..", "           ." };
		static const char* const add[] = { "     ..     ", "     ..     ", "     ..     ", "     ..     ", "     ..     ", "............", "............", "     ..     ", "     ..     ", "     ..     ", "     ..     ", "     ..     " };
		std::vector<const char*> xpm{ "12 12 2 1", "  c None", fg };
		for (const char* row : exact ? search : add)
			xpm.push_back(row);
		host().sci(SCI_REGISTERIMAGE, kImageId, reinterpret_cast<LPARAM>(xpm.data()));
		std::sort(similar.begin(), similar.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
		similar.removeDuplicates();
		g_acSpecial = exact ? QStringLiteral("[Find \"%1\" in WebEdit.ini]").arg(selected) : QStringLiteral("[Add \"%1\" to WebEdit.ini]").arg(selected);
		QStringList list;
		for (const QString& t : similar)
		{
			list << t;
			if (t == closest)
				list << g_acSpecial + QStringLiteral("\r%1").arg(kImageId);
		}
		const QByteArray l = utf8(list.join(QLatin1Char('\n')));
		host().sci(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(l.constData()));
		const QByteArray c = utf8(closest);
		host().sci(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>(c.constData()));
	}
	else
	{
		g_acSpecial = QStringLiteral("Tag not found. Add \"%1\" to WebEdit.ini?").arg(selected);
		const QByteArray l = utf8(g_acSpecial);
		host().sci(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(l.constData()));
	}
	host().sci(SCI_AUTOCSETSEPARATOR, static_cast<WPARAM>(sep));
	host().sci(SCI_AUTOCSETTYPESEPARATOR, static_cast<WPARAM>(typeSep));
	host().sci(SCI_AUTOCSETIGNORECASE, static_cast<WPARAM>(ignoreCase));
	host().sci(SCI_AUTOCSETAUTOHIDE, static_cast<WPARAM>(autoHide));
}

// upstream HandleTag
void handleTag(bool alwaysRecommend = false, bool multi = false)
{
	const auto pos = static_cast<Sci_Position>(host().sci(SCI_GETCURRENTPOS));
	const auto line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
	const auto lineStart = static_cast<Sci_Position>(host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)));
	if (host().sci(SCI_CALLTIPACTIVE))
		host().sci(SCI_CALLTIPCANCEL);
	if (host().sci(SCI_AUTOCACTIVE))
		host().sci(SCI_AUTOCCANCEL);
	QString selected = QString::fromStdString(host().selectedText());
	if (selected.isEmpty())
	{
		// the word at the caret, its last occurrence in the line that ends before the caret
		const auto ws = static_cast<Sci_Position>(host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(pos), 1));
		const auto we = static_cast<Sci_Position>(host().sci(SCI_WORDENDPOSITION, static_cast<WPARAM>(pos), 1));
		const QString tag = range(ws, we);
		const QString lineText = range(lineStart, static_cast<Sci_Position>(host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line))));
		if (lineText.isEmpty())
		{
			if (!multi)
				callTip(QStringLiteral("Empty line"));
			return;
		}
		const int caretChars = static_cast<int>(QString::fromUtf8(QByteArray::fromStdString(host().textRange(lineStart, pos))).size());
		qsizetype found = -1;
		for (qsizetype from = 0; !tag.isEmpty();)
		{
			const qsizetype p = lineText.indexOf(tag, from);
			if (p < 0 || p + tag.size() > caretChars)
				break;
			found = p;
			from = p + 1;
		}
		if (found < 0)
		{
			if (!multi)
				callTip(QStringLiteral("No tag found"));
			return;
		}
		const Sci_Position s = lineStart + static_cast<Sci_Position>(utf8(lineText.left(found)).size());
		host().sci(SCI_SETSEL, static_cast<WPARAM>(s), s + static_cast<Sci_Position>(utf8(tag).size()));
		selected = tag;
	}
	if (selected.trimmed().isEmpty())
	{
		host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)));
		if (!multi)
			callTip(QStringLiteral("No tag here"));
		return;
	}
	if (selected.size() > kMaxKeyLen)
	{
		if (!multi)
			callTip(QStringLiteral("Maximum tag length is %1 characters").arg(kMaxKeyLen));
		return;
	}
	ensureConfig();
	const IniFile ini(iniPath());
	const QString value = ini.get(QStringLiteral("Tags"), selected);
	if (!multi && (value.isEmpty() || alwaysRecommend))
		return showRecommendations(selected, ini);
	if (value.isEmpty())
		return; // multiple selection: an unknown tag skipped
	if (!multi)
		host().sci(SCI_BEGINUNDOACTION);
	const auto selStart = static_cast<Sci_Position>(host().sci(SCI_GETSELECTIONSTART));
	insertExpansion(expand(value, indentText(lineStart, selStart), nullptr), false);
	if (!multi)
		host().sci(SCI_ENDUNDOACTION);
}

void replaceTag()
{
	std::function<void()> single = [] { handleTag(); }, multi = [] { handleTag(false, true); };
	forEachSelection(single, multi);
}

void recommendTags()
{
	if (host().sci(SCI_GETSELECTIONS) <= 1)
		handleTag(true);
	else
		callTip(QStringLiteral("Tag recommendation is not supported in multi-selection mode"));
}

void editConfig()
{
	ensureConfig();
	const std::wstring w = nplx::widen(iniPath().toStdString());
	if (host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str())))
		g_configDirty = true;
	else
		nplx::messageBox("WebEdit", ("Failed to open the configuration file for editing:\n" + iniPath()).toStdString(), true);
}

// upstream EditConfigAddOrFindTag: WebEdit.ini opened at the tag, or with a new line for it in [Tags]
void editConfigAddOrFindTag()
{
	const QString tag = QString::fromStdString(host().selectedText());
	editConfig();
	if (!g_configDirty || tag.isEmpty() || tag.size() > kMaxKeyLen)
		return;
	const QString nl = eol();
	const std::string docStd = host().text();
	const QString doc = QString::fromStdString(docStd);
	const qsizetype tags = doc.indexOf(QStringLiteral("[Tags]"), 0, Qt::CaseInsensitive);
	if (tags < 0)
		return;
	const auto bytes = [&](qsizetype chars) { return static_cast<Sci_Position>(utf8(doc.left(chars)).size()); };
	const IniFile ini(iniPath());
	if (!ini.get(QStringLiteral("Tags"), tag).isEmpty())
	{
		const qsizetype p = doc.indexOf(nl + tag + QLatin1Char('='), tags + 6);
		if (p >= 0)
		{
			const Sci_Position caret = bytes(p + nl.size() + tag.size() + 1);
			host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(caret));
			host().sci(SCI_SCROLLCARET);
			nplx::messageBox("WebEdit", ("Tag found: \"" + tag + "\"").toStdString());
			return;
		}
	}
	if (host().sci(SCI_CANREDO) && !nplx::askYesNo("WebEdit", ("You may lose your \"Redo\" history if you insert the following tag: \"" + tag + "\"\n\nContinue?").toStdString()))
		return;
	// after the last line of [Tags] that is not empty or a comment
	qsizetype next = doc.indexOf(nl + QLatin1Char('['), tags + 6);
	if (next < 0)
		next = doc.size();
	qsizetype insertAt = doc.indexOf(nl, tags);
	if (insertAt < 0 || insertAt > next)
		insertAt = tags + 6;
	for (qsizetype from = insertAt + nl.size(); from < next;)
	{
		qsizetype end = doc.indexOf(nl, from);
		if (end < 0 || end > next)
			end = next;
		const QString l = doc.mid(from, end - from).trimmed();
		if (!l.isEmpty() && !l.startsWith(QLatin1Char(';')) && !l.startsWith(QLatin1Char('#')))
			insertAt = end;
		from = end + nl.size();
	}
	const Sci_Position p = bytes(insertAt);
	host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(p));
	const QByteArray ins = utf8(nl + tag + QLatin1Char('='));
	host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(ins.constData()));
	host().sci(SCI_SCROLLCARET);
	nplx::messageBox("WebEdit", ("Tag added and ready for editing: \"" + tag + "\"").toStdString());
}

void loadConfig()
{
	ensureConfig();
	keysChanged();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "This small freeware plugin allows you to wrap the selected text in tag pairs and expand abbreviations using a hotkey.\nCreated by Alexander Iljin (Amadeus IT Solutions) using XDS Oberon, March 2008 - March 2010.\nPorted to C# by Miguel Febres, April 2021.\nPorted to .NET 8 by Robert Di Pardo, February 2025.\nMaintained by Richard Stockinger since September 2025.\nApache License 2.0.");
}

std::vector<FuncItem> g_funcs;
ShortcutKey g_replaceKey{ false, true, false, 0x0D };	// Alt+Enter
ShortcutKey g_recommendKey{ false, true, true, 0x0D }; // Alt+Shift+Enter

FuncItem* menuItems()
{
	if (!g_funcs.empty())
		return g_funcs.data();
	ensureConfig();
	const IniFile ini(iniPath());
	g_commandKeys.clear();
	for (const QString& k : ini.keys(QStringLiteral("Commands")))
		if (g_commandKeys.size() < kMaxCommands && !ini.get(QStringLiteral("Commands"), k).trimmed().isEmpty())
			g_commandKeys << k;
	g_funcs.clear();
	g_funcs.resize(static_cast<size_t>(g_commandKeys.size()) + (g_commandKeys.isEmpty() ? 0 : 1) + 6);
	size_t i = 0;
	for (int c = 0; c < g_commandKeys.size(); ++c, ++i)
	{
		nplx::setItemName(g_funcs[i], ("WebEdit - " + g_commandKeys[c]).toStdString().c_str());
		g_funcs[i]._pFunc = g_commandFuncs[static_cast<size_t>(c)];
	}
	if (!g_commandKeys.isEmpty())
		++i; // separator
	nplx::setItemName(g_funcs[i], "&Replace Tag");
	g_funcs[i]._pFunc = replaceTag;
	g_funcs[i++]._pShKey = &g_replaceKey;
	nplx::setItemName(g_funcs[i], "R&ecommend Tags");
	g_funcs[i]._pFunc = recommendTags;
	g_funcs[i++]._pShKey = &g_recommendKey;
	++i; // separator
	nplx::setItemName(g_funcs[i], "E&dit Config");
	g_funcs[i++]._pFunc = editConfig;
	nplx::setItemName(g_funcs[i], "&Load Config");
	g_funcs[i++]._pFunc = loadConfig;
	nplx::setItemName(g_funcs[i], "&About...");
	g_funcs[i++]._pFunc = about;
	return g_funcs.data();
}

int menuCount()
{
	menuItems(); // NPLX_PLUGIN_ENTRY_POINTS asks for the count first
	return static_cast<int>(g_funcs.size());
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		if (n->nmhdr.code == NPPN_FILESAVED && g_configDirty
			&& QFileInfo(QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom)))).absoluteFilePath() == QFileInfo(iniPath()).absoluteFilePath())
		{
			g_configDirty = false;
			keysChanged();
		}
		return;
	}
	switch (n->nmhdr.code)
	{
		case SCN_AUTOCCANCELLED: g_acOpened = false; break;
		case SCN_AUTOCSELECTION:
			if (g_acOpened)
			{
				const QString chosen = QString::fromUtf8(n->text ? n->text : "");
				if (chosen == g_acSpecial)
				{
					host().sci(SCI_AUTOCCANCEL);
					g_acOpened = false;
					nplx::post(editConfigAddOrFindTag);
				}
				else if (!IniFile(iniPath()).get(QStringLiteral("Tags"), chosen).isEmpty())
					host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(""));
				else
					g_acOpened = false;
			}
			break;
		case SCN_AUTOCCOMPLETED:
			if (g_acOpened)
			{
				g_acOpened = false;
				handleTag();
			}
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("WebEdit", menuItems(), menuCount(), onNotify, onMessage)
