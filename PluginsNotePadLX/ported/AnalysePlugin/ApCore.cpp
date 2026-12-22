// AnalysePlugin for NotePadLX: patterns, colors and configuration files. See ApCore.h.
// Copyright (c) 2022 Matthias H. GPL v3 or later, see LICENSE.

#include "ApCore.h"

#include <QFile>
#include <QSaveFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

namespace ap
{

const char* const COLOR_NAMES[COLOR_COUNT] = {
	"black", "red", "darkRed", "deepPurple", "darkBlue", "darkGreen", "darkGrey", "liteRed", "brown", "purple",
	"blue", "blueGreen", "grey", "orange", "beige", "pink", "liteBlue", "green", "liteGrey", "darkYellow",
	"liteBeige", "litePink", "cyan", "liteGreen", "white", "yellow", "offWhite", "veryLitePurple", "veryLiteBlue", "veryLiteGrey",
};

static constexpr Color rgb(unsigned r, unsigned g, unsigned b) { return r | (g << 8) | (b << 16); }

const Color COLOR_VALUES[COLOR_COUNT] = {
	rgb(0, 0, 0), rgb(0xFF, 0, 0), rgb(0x80, 0, 0), rgb(0x87, 0x13, 0x97), rgb(0, 0, 0x80),
	rgb(0, 0x80, 0), rgb(64, 64, 64), rgb(0xFF, 0x60, 0x60), rgb(128, 64, 0), rgb(0x80, 0, 0xFF),
	rgb(0, 0, 0xFF), rgb(0, 0x80, 0x80), rgb(128, 128, 128), rgb(0xFF, 0x80, 0), rgb(192, 128, 64),
	rgb(0xFF, 0, 0xFF), rgb(0x6C, 0xA8, 0xE0), rgb(0, 0xBE, 0), rgb(192, 192, 192), rgb(0xFF, 0xC0, 0),
	rgb(0xDB, 0xB7, 0x93), rgb(0xFF, 0x99, 0xDD), rgb(0, 0xFF, 0xFF), rgb(0, 0xFF, 0), rgb(0xFF, 0xFF, 0xFF),
	rgb(0xFF, 0xFF, 0), rgb(0xFF, 0xFB, 0xF0), rgb(0xEF, 0xD8, 0xE9), rgb(0xC4, 0xF9, 0xFD), rgb(224, 224, 224),
};

const char* const SEARCH_TYPES[SearchTypeCount] = { "normal", "escaped", "regex", "rgx_multiline" };
const char* const SELECTION_TYPES[SelectionTypeCount] = { "text", "line" };

QString colorName(Color c)
{
	for (int i = 0; i < COLOR_COUNT; ++i)
		if (COLOR_VALUES[i] == c)
			return QString::fromLatin1(COLOR_NAMES[i]);
	return QStringLiteral("#%1").arg(c & 0xFFFFFF, 6, 16, QLatin1Char('0'));
}

Color colorFromName(const QString& s)
{
	if (s.size() == 7 && s.startsWith(QLatin1Char('#')))
		return s.mid(1).toUInt(nullptr, 16);
	for (int i = 0; i < COLOR_COUNT; ++i)
		if (s == QLatin1String(COLOR_NAMES[i]))
			return COLOR_VALUES[i];
	return COLOR_VALUES[0];
}

static QString boolName(bool b) { return b ? QStringLiteral("true") : QStringLiteral("false"); }

void Pattern::setSearchType(const QString& s)
{
	for (int i = 0; i < SearchTypeCount; ++i)
		if (s == QLatin1String(SEARCH_TYPES[i]))
			searchType = static_cast<SearchType>(i);
}

void Pattern::setSelection(const QString& s)
{
	for (int i = 0; i < SelectionTypeCount; ++i)
		if (s == QLatin1String(SELECTION_TYPES[i]))
			selection = static_cast<SelectionType>(i);
}

bool Pattern::sameSearch(const Pattern& o) const
{
	return doSearch == o.doSearch && searchText == o.searchText && searchType == o.searchType && wholeWord == o.wholeWord && matchCase == o.matchCase;
}

bool Pattern::operator==(const Pattern& o) const
{
	return sameSearch(o) && orderNum == o.orderNum && color == o.color && bgColor == o.bgColor && hideText == o.hideText
		&& selection == o.selection && comment == o.comment && group == o.group && bold == o.bold && italic == o.italic && underlined == o.underlined;
}

QString Pattern::options() const
{
	return QStringList{ QString::fromLatin1(SEARCH_TYPES[searchType]), boolName(matchCase), boolName(wholeWord), boolName(doSearch), boolName(hideText),
		colorName(color), QString::fromLatin1(SELECTION_TYPES[selection]), colorName(bgColor) }.join(QLatin1Char(','));
}

void Pattern::setOptions(const QString& s)
{
	const QStringList parts = s.split(QLatin1Char(','), Qt::SkipEmptyParts);
	auto isTrue = [&](int i) { return parts[i] == QLatin1String("true"); };
	for (int i = 0; i < parts.size(); ++i)
		switch (i)
		{
			case 0: setSearchType(parts[i]); break;
			case 1: matchCase = isTrue(i); break;
			case 2: wholeWord = isTrue(i); break;
			case 3: doSearch = isTrue(i); break;
			case 4: hideText = isTrue(i); break;
			case 5: color = colorFromName(parts[i]); break;
			case 6: setSelection(parts[i]); break;
			case 7: bgColor = colorFromName(parts[i]); break;
			default: break;
		}
}

bool readConfig(const QString& path, std::vector<Pattern>& patterns, QString* error)
{
	patterns.clear();
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
	{
		if (error)
			*error = f.errorString();
		return false;
	}
	QXmlStreamReader xml(&f);
	bool isAnalyseDoc = false;
	if (xml.readNextStartElement() && xml.name() == QLatin1String("AnalyseDoc"))
	{
		isAnalyseDoc = true;
		while (xml.readNextStartElement())
		{
			if (xml.name() != QLatin1String("SearchText"))
			{
				xml.skipCurrentElement();
				continue;
			}
			const QXmlStreamAttributes attributes = xml.attributes();
			Pattern p;
			auto value = [&](const char* name) { return attributes.value(QLatin1String(name)).toString(); };
			auto flag = [&](const char* name, bool& target) {
				if (const QString v = value(name); !v.isEmpty())
					target = v == QLatin1String("true");
			};
			p.orderNum = value("orderNum");
			flag("doSearch", p.doSearch);
			p.setSearchType(value("searchType"));
			flag("matchCase", p.matchCase);
			flag("wholeWord", p.wholeWord);
			p.setSelection(value("select"));
			flag("hide", p.hideText);
			flag("bold", p.bold);
			flag("italic", p.italic);
			flag("underlined", p.underlined);
			if (const QString v = value("color"); !v.isEmpty())
				p.color = colorFromName(v);
			if (const QString v = value("bgColor"); !v.isEmpty())
				p.bgColor = colorFromName(v);
			p.comment = value("comment");
			p.group = value("group");
			p.searchText = xml.readElementText(QXmlStreamReader::IncludeChildElements);
			if (!p.searchText.isEmpty())
				patterns.push_back(p);
		}
	}
	if (xml.hasError())
	{
		patterns.clear();
		if (error)
			*error = QStringLiteral("%1 in line %2 ").arg(xml.errorString()).arg(xml.lineNumber());
		return false;
	}
	if (!isAnalyseDoc && error)
		*error = QStringLiteral("No AnalyseDoc element");
	return isAnalyseDoc;
}

bool writeConfig(const QString& path, const Entries& entries, bool hits)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	QXmlStreamWriter xml(&f);
	xml.setAutoFormatting(true);
	xml.writeStartDocument();
	xml.writeStartElement(QStringLiteral("AnalyseDoc"));
	xml.writeAttribute(QStringLiteral("xmlns:xsi"), QStringLiteral("http://www.w3.org/2001/XMLSchema-instance"));
	xml.writeAttribute(QStringLiteral("xsi:noNamespaceSchemaLocation"), QStringLiteral("./AnalyseDoc.xsd"));
	const Pattern def;
	for (const Entry& e : entries)
	{
		const Pattern& p = e.pattern;
		xml.writeStartElement(QStringLiteral("SearchText"));
		auto write = [&](const char* name, const QString& value, bool isDefault) {
			if (!isDefault)
				xml.writeAttribute(QLatin1String(name), value);
		};
		write("orderNum", p.orderNum, p.orderNum.isEmpty());
		write("doSearch", boolName(p.doSearch), p.doSearch == def.doSearch);
		write("searchType", QString::fromLatin1(SEARCH_TYPES[p.searchType]), p.searchType == def.searchType);
		write("matchCase", boolName(p.matchCase), p.matchCase == def.matchCase);
		write("wholeWord", boolName(p.wholeWord), p.wholeWord == def.wholeWord);
		write("select", QString::fromLatin1(SELECTION_TYPES[p.selection]), p.selection == def.selection);
		write("hide", boolName(p.hideText), p.hideText == def.hideText);
		write("bold", boolName(p.bold), p.bold == def.bold);
		write("italic", boolName(p.italic), p.italic == def.italic);
		write("underlined", boolName(p.underlined), p.underlined == def.underlined);
		write("color", colorName(p.color), p.color == def.color);
		write("bgColor", colorName(p.bgColor), p.bgColor == def.bgColor);
		write("comment", p.comment, p.comment.isEmpty());
		write("group", p.group, p.group.isEmpty());
		if (hits)
			write("hits", QString::number(e.found.size()), e.dirty);
		xml.writeCharacters(p.searchText);
		xml.writeEndElement();
	}
	xml.writeEndElement();
	xml.writeEndDocument();
	return !xml.hasError() && f.commit();
}

std::string unescape(const QString& s)
{
	QString out;
	for (qsizetype i = 0; i < s.size(); ++i)
	{
		if (s[i] != QLatin1Char('\\') || i + 1 >= s.size())
		{
			out += s[i];
			continue;
		}
		const char c = s[++i].toLatin1();
		int size = 0, base = 0;
		switch (c)
		{
			case 'r': out += QLatin1Char('\r'); continue;
			case 'n': out += QLatin1Char('\n'); continue;
			case 't': out += QLatin1Char('\t'); continue;
			case '0': out += QChar(u'\0'); continue;
			case '\\': out += QLatin1Char('\\'); continue;
			case 'b': size = 8; base = 2; break;
			case 'o': size = 3; base = 8; break;
			case 'd': size = 3; base = 10; break;
			case 'x': size = 2; base = 16; break;
			case 'u': size = 4; base = 16; break;
			default: break;
		}
		bool ok = false;
		if (size && i + size < s.size())
		{
			const QString digits = s.mid(i + 1, size);
			const uint value = digits.toUInt(&ok, base);
			ok = ok && digits[0].isLetterOrNumber();
			if (ok)
			{
				out += QChar(static_cast<char16_t>(value));
				i += size;
			}
		}
		if (!ok) // unknown sequence: regular text
		{
			out += QLatin1Char('\\');
			out += s[i];
		}
	}
	return out.toStdString();
}

QString joinHistory(const QStringList& items)
{
	QStringList escaped;
	for (QString item : items)
		if (!item.isEmpty())
			escaped << item.replace(QLatin1Char('|'), QLatin1String("||"));
	return escaped.join(QLatin1Char('|'));
}

QStringList splitHistory(const QString& s)
{
	QStringList items;
	QString item;
	for (qsizetype i = 0; i < s.size(); ++i)
	{
		if (s[i] == QLatin1Char('|'))
		{
			if (i + 1 >= s.size() || s[i + 1] != QLatin1Char('|'))
			{
				items << item;
				item.clear();
				continue;
			}
			++i;
		}
		item += s[i];
	}
	items << item;
	items.removeAll(QString());
	return items;
}

}
