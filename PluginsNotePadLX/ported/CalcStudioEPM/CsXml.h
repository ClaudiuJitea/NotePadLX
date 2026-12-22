// A small XML tree with the parts of System.Xml.Linq that CalcStudio uses. GPL v3, see CalcStudioEPM.cpp.
//
// NPLX: own tree instead of QDomDocument: EPM's files have to be written back with their attributes in the same order
//       and their CDATA sections kept.

#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

namespace calc
{

// an error for the user; http: the status code of the service, 0 if none
class EpmException : public std::exception
{
public:
	explicit EpmException(QString message, int http = 0) : _message(std::move(message)), _http(http), _utf8(_message.toUtf8()) {}
	const QString& message() const { return _message; }
	int http() const { return _http; }
	const char* what() const noexcept override { return _utf8.constData(); }

private:
	QString _message;
	int _http;
	QByteArray _utf8;
};

QString messageOf(const std::exception& e);

struct XNode;
using El = std::shared_ptr<XNode>;
using Els = QList<El>;

struct XNode
{
	enum Kind { Element, Text, CData, Comment };
	Kind kind = Element;
	QString name;                              // local name of an element
	QString text;                              // the other kinds
	QList<std::pair<QString, QString>> attributes;
	Els nodes;
	XNode* parent = nullptr;

	~XNode();
};

// All of these take a null element (LINQ's ?.) and give a null string or an empty list for it.
El newElement(const QString& name, const QList<std::pair<QString, QString>>& attributes = {}, const QString& value = {});
El newText(const QString& text, XNode::Kind kind = XNode::Text);
El parseXml(const QString& text);              // throws EpmException; the root element
El parseXmlBytes(const QByteArray& bytes);
El loadXml(const QString& path);
El clone(const El& e);                         // a deep copy without a parent

QString attr(const El& e, const char* name);   // null when missing
void setAttr(const El& e, const char* name, const QString& value); // a null value removes it
QString valueOf(const El& e);                  // all the text inside; null for a null element
void setValue(const El& e, const QString& value);

Els children(const El& e, const char* name = nullptr);
El child(const El& e, const char* name);
Els descendants(const El& e, const char* name = nullptr, bool andSelf = false);
El findScript(const El& root);                 // the first <script>, in any case

void add(const El& parent, const El& node);
void addFirst(const El& parent, const El& node);
void insertBefore(const El& reference, const El& node);
void insertAfter(const El& reference, const El& node);
void removeNode(const El& node);
El sharedOf(XNode* node);                      // the owner's pointer (null for a root)
El parentOf(const El& node);

// <property name="x">value</property>, the way Calculation Manager keeps everything
El propElement(const El& e, const QString& name, Qt::CaseSensitivity cs = Qt::CaseSensitive);
QString prop(const El& e, const QString& name);          // "" when missing
QString propOrNull(const El& e, const QString& name);    // name in any case

QString toXml(const El& e);                    // like XElement.ToString(DisableFormatting)
QString toXmlIndented(const El& e);            // like XElement.ToString()

// the rule files as EPM writes them
QString calcXml(const El& root);
QString hpXml(const El& root);

} // namespace calc
