// The EditorConfig core for the NotePadLX port of the EditorConfig plugin (see EditorConfigCore.h).
// GNU General Public License version 2 or later.

#include "EditorConfigCore.h"

#include <QFile>
#include <QRegularExpression>
#include <QTextStream>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace ecore
{
namespace
{
	std::string lower(std::string s)
	{
		std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return s;
	}

	struct Range
	{
		long long lo, hi;
	};

	// spec "Glob Expressions": *, **, ?, [seq], [!seq], {s1,s2,s3}, {num1..num2}, and \ escapes
	QString globToRegex(const std::string& glob, std::vector<Range>& ranges)
	{
		QString re;
		const size_t n = glob.size();
		int braceDepth = 0;
		auto matchingBrace = [&](size_t open) -> size_t {
			int depth = 0;
			for (size_t k = open + 1; k < n; ++k)
			{
				const char c = glob[k];
				if (c == '\\')
					++k;
				else if (c == '{')
					++depth;
				else if (c == '}')
				{
					if (depth == 0)
						return k;
					--depth;
				}
			}
			return std::string::npos;
		};
		std::vector<bool> braceIsList; // for each open brace being converted
		for (size_t i = 0; i < n; ++i)
		{
			const char c = glob[i];
			switch (c)
			{
				case '\\':
					if (i + 1 < n)
						re += QRegularExpression::escape(QString(QChar(glob[++i])));
					else
						re += QStringLiteral("\\\\");
					break;
				case '*':
					if (i + 1 < n && glob[i + 1] == '*')
					{
						// "/**/" matches one "/" too (zero directories)
						const bool slashBefore = !re.isEmpty() && re.endsWith(QLatin1Char('/'));
						const bool slashAfter = i + 2 < n && glob[i + 2] == '/';
						if (slashBefore && slashAfter)
						{
							re.chop(1);
							re += QStringLiteral("(?:/|/.*/)");
							i += 2;
						}
						else
						{
							re += QStringLiteral(".*");
							++i;
						}
					}
					else
						re += QStringLiteral("[^/]*");
					break;
				case '?':
					re += QStringLiteral("[^/]");
					break;
				case '[':
				{
					// a bracket holding "/" is literal; an unclosed one too
					size_t close = i + 1;
					if (close < n && glob[close] == '!')
						++close;
					if (close < n && glob[close] == ']')
						++close;
					bool slash = false;
					while (close < n && glob[close] != ']')
					{
						if (glob[close] == '/')
							slash = true;
						if (glob[close] == '\\')
							++close;
						++close;
					}
					if (close >= n || slash)
					{
						re += QStringLiteral("\\[");
						break;
					}
					QString cls = QStringLiteral("[");
					size_t k = i + 1;
					if (glob[k] == '!' || glob[k] == '^')
					{
						cls += QLatin1Char('^');
						++k;
					}
					for (; k < close; ++k)
					{
						const char d = glob[k];
						if (d == '\\' && k + 1 < close)
							cls += QRegularExpression::escape(QString(QChar(glob[++k])));
						else if (d == '[' || d == ']' || d == '^' || d == '\\')
							cls += QLatin1Char('\\') + QChar(d);
						else
							cls += QChar(d);
					}
					cls += QLatin1Char(']');
					re += cls;
					i = close;
					break;
				}
				case '{':
				{
					const size_t close = matchingBrace(i);
					if (close == std::string::npos)
					{
						re += QStringLiteral("\\{");
						break;
					}
					const std::string inner = glob.substr(i + 1, close - i - 1);
					// {num1..num2}
					static const QRegularExpression numRange(QStringLiteral("^([+-]?\\d+)\\.\\.([+-]?\\d+)$"));
					const QRegularExpressionMatch m = numRange.match(QString::fromStdString(inner));
					if (m.hasMatch())
					{
						long long a = m.captured(1).toLongLong(), b = m.captured(2).toLongLong();
						ranges.push_back({ std::min(a, b), std::max(a, b) });
						re += QStringLiteral("([+-]?\\d+)");
						i = close;
						break;
					}
					// a list needs a comma at its own depth
					bool comma = false;
					int depth = 0;
					for (size_t k = i + 1; k < close; ++k)
					{
						if (glob[k] == '\\')
							++k;
						else if (glob[k] == '{')
							++depth;
						else if (glob[k] == '}')
							--depth;
						else if (glob[k] == ',' && depth == 0)
							comma = true;
					}
					braceIsList.push_back(comma);
					re += comma ? QStringLiteral("(?:") : QStringLiteral("\\{");
					++braceDepth;
					break;
				}
				case '}':
					if (braceDepth > 0)
					{
						const bool list = braceIsList.back();
						braceIsList.pop_back();
						--braceDepth;
						re += list ? QStringLiteral(")") : QStringLiteral("\\}");
					}
					else
						re += QStringLiteral("\\}");
					break;
				case ',':
					re += (braceDepth > 0 && braceIsList.back()) ? QStringLiteral("|") : QStringLiteral(",");
					break;
				case '/':
					re += QLatin1Char('/'); // not escaped: "/**/" is found by its slashes
					break;
				default:
					re += QRegularExpression::escape(QString(QChar(c)));
					break;
			}
		}
		return re;
	}

	struct Section
	{
		std::string glob;
		Properties props;
	};

	struct File
	{
		bool root = false;
		std::vector<Section> sections;
	};

	bool readFile(const std::string& path, File& file)
	{
		QFile f(QString::fromStdString(path));
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
			return false;
		QTextStream in(&f);
		in.setEncoding(QStringConverter::Utf8);
		Section* current = nullptr;
		while (!in.atEnd())
		{
			const QString line = in.readLine().trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#')))
				continue;
			if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			{
				file.sections.push_back({ line.mid(1, line.size() - 2).toStdString(), {} });
				current = &file.sections.back();
				continue;
			}
			const int eq = line.indexOf(QLatin1Char('='));
			if (eq <= 0)
				continue;
			const std::string key = lower(line.left(eq).trimmed().toStdString());
			std::string value = line.mid(eq + 1).trimmed().toStdString();
			if (key.size() > 1024 || value.size() > 4096)
				continue;
			if (!current)
			{
				if (key == "root")
					file.root = lower(value) == "true";
				continue;
			}
			auto it = std::find_if(current->props.begin(), current->props.end(), [&](const auto& p) { return p.first == key; });
			if (it != current->props.end())
				it->second = value;
			else
				current->props.emplace_back(key, value);
		}
		return true;
	}

	void set(Properties& props, const std::string& key, const std::string& value)
	{
		auto it = std::find_if(props.begin(), props.end(), [&](const auto& p) { return p.first == key; });
		if (it != props.end())
			it->second = value;
		else
			props.emplace_back(key, value);
	}

	const std::string* get(const Properties& props, const std::string& key)
	{
		auto it = std::find_if(props.begin(), props.end(), [&](const auto& p) { return p.first == key; });
		return it != props.end() ? &it->second : nullptr;
	}
}

bool globMatches(const std::string& dir, const std::string& glob, const std::string& path)
{
	if (glob.empty() || glob.size() > 4096)
		return false;
	std::string pattern;
	if (glob.find('/') == std::string::npos)
		pattern = "**/" + glob; // a name without "/" matches in any directory
	else
		pattern = glob[0] == '/' ? glob.substr(1) : glob;
	std::vector<Range> ranges;
	QString escapedDir = QRegularExpression::escape(QString::fromStdString(dir == "/" ? std::string() : dir));
	const QString re = QStringLiteral("^") + escapedDir + QStringLiteral("/") + globToRegex(pattern, ranges) + QStringLiteral("$");
	// "<dir>/**/x": the "/**/" joins "<dir>" and the pattern
	QString fixed = re;
	const QString lead = QStringLiteral("^") + escapedDir + QStringLiteral("/.*/");
	if (pattern.rfind("**/", 0) == 0 && fixed.startsWith(lead))
		fixed = QStringLiteral("^") + escapedDir + QStringLiteral("(?:/|/.*/)") + fixed.mid(lead.size());
	const QRegularExpression rx(fixed, QRegularExpression::DotMatchesEverythingOption);
	if (!rx.isValid())
		return false;
	const QRegularExpressionMatch m = rx.match(QString::fromStdString(path));
	if (!m.hasMatch())
		return false;
	for (size_t i = 0; i < ranges.size(); ++i)
	{
		const QString num = m.captured(static_cast<int>(i) + 1);
		// a number in a range has no leading zero
		QString digits = num;
		if (digits.startsWith(QLatin1Char('+')) || digits.startsWith(QLatin1Char('-')))
			digits = digits.mid(1);
		if (digits.size() > 1 && digits.startsWith(QLatin1Char('0')))
			return false;
		const long long v = num.toLongLong();
		if (v < ranges[i].lo || v > ranges[i].hi)
			return false;
	}
	return true;
}

Properties propertiesOf(const std::string& absolutePath, std::string* error)
{
	Properties props;
	if (absolutePath.empty() || absolutePath[0] != '/')
	{
		if (error)
			*error = "not a full path";
		return props;
	}
	// the directories from the file's up to "/", stopping at a root file
	std::vector<std::pair<std::string, File>> files;
	std::string dir = absolutePath.substr(0, absolutePath.find_last_of('/'));
	while (true)
	{
		const std::string d = dir.empty() ? std::string("/") : dir;
		File f;
		if (readFile((dir.empty() ? std::string() : dir) + "/.editorconfig", f))
		{
			const bool root = f.root;
			files.emplace_back(d, std::move(f));
			if (root)
				break;
		}
		if (dir.empty())
			break;
		dir = dir.substr(0, dir.find_last_of('/'));
	}
	// the farthest first: the closer ones override
	for (auto it = files.rbegin(); it != files.rend(); ++it)
		for (const Section& s : it->second.sections)
			if (globMatches(it->first, s.glob, absolutePath))
				for (const auto& [k, v] : s.props)
					set(props, k, v);
	// spec: the values of the known properties are case insensitive (lower case)
	for (auto& [k, v] : props)
		if (k == "indent_style" || k == "indent_size" || k == "tab_width" || k == "end_of_line" || k == "charset"
			|| k == "insert_final_newline" || k == "trim_trailing_whitespace" || k == "root")
			v = lower(v);
	// editorconfig-core's post-processing (version 0.12 and later)
	const std::string* style = get(props, "indent_style");
	const std::string* size = get(props, "indent_size");
	if (style && *style == "tab" && !size)
		set(props, "indent_size", "tab");
	size = get(props, "indent_size");
	const std::string* tab = get(props, "tab_width");
	if (size && *size != "tab" && !tab)
		set(props, "tab_width", *size);
	size = get(props, "indent_size");
	tab = get(props, "tab_width");
	if (size && *size == "tab" && tab)
		set(props, "indent_size", *tab);
	return props;
}
}
