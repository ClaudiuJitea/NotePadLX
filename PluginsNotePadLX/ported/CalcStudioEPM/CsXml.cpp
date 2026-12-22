// A small XML tree, see CsXml.h. GPL v3, see CalcStudioEPM.cpp.

#include "CsXml.h"

#include <QFile>
#include <QXmlStreamReader>

namespace calc
{

QString messageOf(const std::exception& e)
{
	if (const auto* own = dynamic_cast<const EpmException*>(&e))
		return own->message();
	return QString::fromUtf8(e.what());
}

XNode::~XNode()
{
	for (const El& n : nodes)
		if (n && n->parent == this)
			n->parent = nullptr;
}

El newElement(const QString& name, const QList<std::pair<QString, QString>>& attributes, const QString& value)
{
	auto e = std::make_shared<XNode>();
	e->name = name;
	e->attributes = attributes;
	if (!value.isEmpty())
		add(e, newText(value));
	return e;
}

El newText(const QString& text, XNode::Kind kind)
{
	auto n = std::make_shared<XNode>();
	n->kind = kind;
	n->text = text;
	return n;
}

namespace
{

El read(QXmlStreamReader& xml)
{
	El root;
	XNode* current = nullptr;
	while (!xml.atEnd())
	{
		switch (xml.readNext())
		{
		case QXmlStreamReader::StartElement:
		{
			auto e = std::make_shared<XNode>();
			e->name = xml.name().toString();
			for (const QXmlStreamAttribute& a : xml.attributes())
				e->attributes.append({ a.name().toString(), a.value().toString() });
			if (current)
			{
				e->parent = current;
				current->nodes.append(e);
			}
			else
				root = e;
			current = e.get();
			break;
		}
		case QXmlStreamReader::EndElement:
			if (current)
				current = current->parent;
			break;
		case QXmlStreamReader::Characters:
			// blank text between elements is only layout
			if (current && (xml.isCDATA() || !xml.isWhitespace()))
			{
				El t = newText(xml.text().toString(), xml.isCDATA() ? XNode::CData : XNode::Text);
				t->parent = current;
				current->nodes.append(t);
			}
			break;
		case QXmlStreamReader::Comment:
			if (current)
			{
				El t = newText(xml.text().toString(), XNode::Comment);
				t->parent = current;
				current->nodes.append(t);
			}
			break;
		case QXmlStreamReader::EntityReference:
			throw EpmException(QStringLiteral("Reference to undeclared entity '%1'.").arg(xml.name()));
		default:
			break;
		}
	}
	if (xml.hasError() || !root)
		throw EpmException(QStringLiteral("%1 Line %2, position %3.").arg(xml.hasError() ? xml.errorString() : QStringLiteral("Root element is missing."))
			.arg(xml.lineNumber()).arg(xml.columnNumber()));
	return root;
}

QString escaped(QString s, bool attribute)
{
	s.replace(QLatin1Char('&'), QLatin1String("&amp;")).replace(QLatin1Char('<'), QLatin1String("&lt;"));
	if (attribute)
		s.replace(QLatin1Char('"'), QLatin1String("&quot;"));
	return s;
}

QString cdata(QString s)
{
	// "]]>" can't be inside a CDATA section: two sections
	return QLatin1String("<![CDATA[") + s.replace(QLatin1String("]]>"), QLatin1String("]]]]><![CDATA[>")) + QLatin1String("]]>");
}

} // namespace

El parseXml(const QString& text)
{
	QXmlStreamReader xml(text);
	return read(xml);
}

El parseXmlBytes(const QByteArray& bytes)
{
	QXmlStreamReader xml(bytes);
	return read(xml);
}

El loadXml(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		throw EpmException(QStringLiteral("%1: %2").arg(path, f.errorString()));
	return parseXmlBytes(f.readAll());
}

El clone(const El& e)
{
	if (!e)
		return {};
	auto c = std::make_shared<XNode>();
	c->kind = e->kind;
	c->name = e->name;
	c->text = e->text;
	c->attributes = e->attributes;
	for (const El& n : e->nodes)
	{
		El k = clone(n);
		k->parent = c.get();
		c->nodes.append(k);
	}
	return c;
}

QString attr(const El& e, const char* name)
{
	if (e)
		for (const auto& [n, v] : e->attributes)
			if (n == QLatin1String(name))
				return v.isNull() ? QStringLiteral("") : v;
	return {};
}

void setAttr(const El& e, const char* name, const QString& value)
{
	for (qsizetype i = 0; i < e->attributes.size(); ++i)
		if (e->attributes[i].first == QLatin1String(name))
		{
			if (value.isNull())
				e->attributes.removeAt(i);
			else
				e->attributes[i].second = value;
			return;
		}
	if (!value.isNull())
		e->attributes.append({ QString::fromLatin1(name), value });
}

static void collectText(const XNode* e, QString& out)
{
	for (const El& n : e->nodes)
	{
		if (n->kind == XNode::Text || n->kind == XNode::CData)
			out += n->text;
		else if (n->kind == XNode::Element)
			collectText(n.get(), out);
	}
}

QString valueOf(const El& e)
{
	if (!e)
		return {};
	QString out = QStringLiteral("");
	collectText(e.get(), out);
	return out;
}

void setValue(const El& e, const QString& value)
{
	for (const El& n : e->nodes)
		n->parent = nullptr;
	e->nodes.clear();
	if (!value.isEmpty())
		add(e, newText(value));
}

Els children(const El& e, const char* name)
{
	Els out;
	if (e)
		for (const El& n : e->nodes)
			if (n->kind == XNode::Element && (!name || n->name == QLatin1String(name)))
				out.append(n);
	return out;
}

El child(const El& e, const char* name)
{
	if (e)
		for (const El& n : e->nodes)
			if (n->kind == XNode::Element && n->name == QLatin1String(name))
				return n;
	return {};
}

static void collect(const El& e, const char* name, Els& out)
{
	for (const El& n : e->nodes)
		if (n->kind == XNode::Element)
		{
			if (!name || n->name == QLatin1String(name))
				out.append(n);
			collect(n, name, out);
		}
}

Els descendants(const El& e, const char* name, bool andSelf)
{
	Els out;
	if (!e)
		return out;
	if (andSelf && (!name || e->name == QLatin1String(name)))
		out.append(e);
	collect(e, name, out);
	return out;
}

El findScript(const El& root)
{
	for (const El& e : descendants(root, nullptr, true))
		if (e->name.compare(QLatin1String("script"), Qt::CaseInsensitive) == 0)
			return e;
	return {};
}

void add(const El& parent, const El& node)
{
	removeNode(node);
	node->parent = parent.get();
	parent->nodes.append(node);
}

void addFirst(const El& parent, const El& node)
{
	removeNode(node);
	node->parent = parent.get();
	parent->nodes.prepend(node);
}

static void insertAt(const El& reference, const El& node, int offset)
{
	XNode* p = reference->parent;
	if (!p)
		return;
	removeNode(node);
	node->parent = p;
	p->nodes.insert(p->nodes.indexOf(reference) + offset, node);
}

void insertBefore(const El& reference, const El& node) { insertAt(reference, node, 0); }
void insertAfter(const El& reference, const El& node) { insertAt(reference, node, 1); }

void removeNode(const El& node)
{
	if (!node || !node->parent)
		return;
	const El keep = node; // node may be the list's own element
	XNode* p = keep->parent;
	keep->parent = nullptr;
	p->nodes.removeOne(keep);
}

El sharedOf(XNode* node)
{
	if (node && node->parent)
		for (const El& n : node->parent->nodes)
			if (n.get() == node)
				return n;
	return {};
}

El parentOf(const El& node) { return node ? sharedOf(node->parent) : El(); }

El propElement(const El& e, const QString& name, Qt::CaseSensitivity cs)
{
	if (e)
		for (const El& n : e->nodes)
			if (n->kind == XNode::Element && n->name == QLatin1String("property") && attr(n, "name").compare(name, cs) == 0)
				return n;
	return {};
}

QString prop(const El& e, const QString& name)
{
	const El p = propElement(e, name);
	return p ? valueOf(p) : QStringLiteral("");
}

QString propOrNull(const El& e, const QString& name) { return valueOf(propElement(e, name, Qt::CaseInsensitive)); }

namespace
{

QString netEscaped(QString s, bool attribute)
{
	s = escaped(s, attribute).replace(QLatin1Char('>'), QLatin1String("&gt;"));
	if (attribute)
		s.replace(QLatin1Char('\r'), QLatin1String("&#xD;")).replace(QLatin1Char('\n'), QLatin1String("&#xA;")).replace(QLatin1Char('\t'), QLatin1String("&#x9;"));
	return s;
}

void writeNet(QString& out, const El& e, int depth, bool indent)
{
	switch (e->kind)
	{
	case XNode::Text: out += netEscaped(e->text, false); return;
	case XNode::CData: out += cdata(e->text); return;
	case XNode::Comment: out += QLatin1String("<!--") + e->text + QLatin1String("-->"); return;
	case XNode::Element: break;
	}
	out += QLatin1Char('<') + e->name;
	for (const auto& [n, v] : e->attributes)
		out += QLatin1Char(' ') + n + QLatin1String("=\"") + netEscaped(v, true) + QLatin1Char('"');
	if (e->nodes.isEmpty())
	{
		out += QLatin1String(" />");
		return;
	}
	out += QLatin1Char('>');
	bool layout = indent;
	for (const El& n : e->nodes)
		if (n->kind == XNode::Text || n->kind == XNode::CData)
			layout = false;
	for (const El& n : e->nodes)
	{
		if (layout)
			out += QLatin1Char('\n') + QString(2 * (depth + 1), QLatin1Char(' '));
		writeNet(out, n, depth + 1, layout);
	}
	if (layout)
		out += QLatin1Char('\n') + QString(2 * depth, QLatin1Char(' '));
	out += QLatin1String("</") + e->name + QLatin1Char('>');
}

void writeEpm(QString& out, const El& e, int depth, bool indent, bool emptyAsPair)
{
	switch (e->kind)
	{
	case XNode::Text: out += escaped(e->text, false).replace(QLatin1String("]]>"), QLatin1String("]]&gt;")); return;
	case XNode::CData: out += cdata(e->text); return;
	case XNode::Comment: out += QLatin1String("<!--") + e->text + QLatin1String("-->"); return;
	case XNode::Element: break;
	}
	out += QLatin1Char('<') + e->name;
	for (const auto& [n, v] : e->attributes)
		out += QLatin1Char(' ') + n + QLatin1String("=\"") + escaped(v, true) + QLatin1Char('"');
	if (e->nodes.isEmpty())
	{
		out += emptyAsPair ? QLatin1String("></") + e->name + QLatin1Char('>') : QStringLiteral("/>");
		return;
	}
	out += QLatin1Char('>');
	bool onlyElements = true;
	for (const El& n : e->nodes)
		if (n->kind == XNode::Text || n->kind == XNode::CData)
			onlyElements = false;
	if (indent && onlyElements)
	{
		for (const El& n : e->nodes)
		{
			out += QLatin1Char('\n') + QString(2 * (depth + 1), QLatin1Char(' '));
			writeEpm(out, n, depth + 1, indent, emptyAsPair);
		}
		out += QLatin1Char('\n') + QString(2 * depth, QLatin1Char(' '));
	}
	else // text stays inline: <property name="x">Vision</property>
		for (const El& n : e->nodes)
			writeEpm(out, n, depth, false, emptyAsPair);
	out += QLatin1String("</") + e->name + QLatin1Char('>');
}

} // namespace

QString toXml(const El& e)
{
	QString out;
	writeNet(out, e, 0, false);
	return out;
}

QString toXmlIndented(const El& e)
{
	QString out;
	writeNet(out, e, 0, true);
	return out;
}

QString calcXml(const El& root)
{
	QString out = QStringLiteral("<?xml version = '1.0' encoding = 'UTF-8'?>\n");
	writeEpm(out, root, 0, false, false);
	return out;
}

QString hpXml(const El& root)
{
	QString out = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n");
	writeEpm(out, root, 0, true, true);
	return out;
}

} // namespace calc
