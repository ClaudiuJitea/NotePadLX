/** @file nplx_regex.hpp
 * NPLX: what the plugin used of jpcre2 (a PCRE2 C++ wrapper), on QRegularExpression, which is PCRE2 too, so the
 * upstream patterns (DEFINE groups, subroutine calls, \K, possessive quantifiers) work unchanged.
 * Subjects and results are UTF-8 std::string, as with jpcre2::select<char>.
 **/

#pragma once

#include <map>
#include <string>
#include <vector>

#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace nplxre {

	using Named = std::map<std::string, std::string>;
	using Numbered = std::vector<std::string>;

	inline QRegularExpression make(const std::string& pattern, bool multiline = false, bool caseless = false)
	{
		QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
		if (multiline)
			options |= QRegularExpression::MultilineOption;
		if (caseless)
			options |= QRegularExpression::CaseInsensitiveOption;
		return QRegularExpression(QString::fromStdString(pattern), options);
	}

	// every match (or only the first when global is false), by group name
	inline std::vector<Named> matchNamed(const QRegularExpression& re, const std::string& subject, bool global = true)
	{
		std::vector<Named> results;
		const QStringList names = re.namedCaptureGroups();
		auto collect = [&](const QRegularExpressionMatch& m) {
			Named named;
			for (int i = 1; i < names.size(); ++i)
				if (!names[i].isEmpty())
					named[names[i].toStdString()] = m.captured(i).toStdString();
			results.push_back(std::move(named));
		};
		const QString text = QString::fromStdString(subject);
		if (global)
		{
			auto it = re.globalMatch(text);
			while (it.hasNext())
				collect(it.next());
		}
		else if (const QRegularExpressionMatch m = re.match(text); m.hasMatch())
			collect(m);
		return results;
	}

	// every match (or only the first when global is false), by group number (0 = the whole match)
	inline std::vector<Numbered> matchNumbered(const QRegularExpression& re, const std::string& subject, bool global = true)
	{
		std::vector<Numbered> results;
		auto collect = [&](const QRegularExpressionMatch& m) {
			Numbered numbered;
			for (int i = 0; i <= re.captureCount(); ++i)
				numbered.push_back(m.captured(i).toStdString());
			results.push_back(std::move(numbered));
		};
		const QString text = QString::fromStdString(subject);
		if (global)
		{
			auto it = re.globalMatch(text);
			while (it.hasNext())
				collect(it.next());
		}
		else if (const QRegularExpressionMatch m = re.match(text); m.hasMatch())
			collect(m);
		return results;
	}

	inline std::string replaceAll(const QRegularExpression& re, const std::string& subject, const std::string& replacement)
	{
		return QString::fromStdString(subject).replace(re, QString::fromStdString(replacement)).toStdString();
	}

} // namespace nplxre
