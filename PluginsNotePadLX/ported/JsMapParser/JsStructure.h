// The structure of a JavaScript source: its functions and objects, comments, tasks and syntax errors.
// From JavaScript Map Parser 4.2 (JsParser.Core), Copyright (C) 2016 by Oleksandr Boiko, MIT license (see LICENSE).
#pragma once

#include <QString>
#include <QStringList>

#include <vector>

namespace js
{

enum class NodeType { Function, AnonymousFunction, Object };

// a node of the tree (upstream: Hierarchy<CodeNode>). Lines from 1, columns (UTF-16 units) from 0
struct CodeNode
{
	QString alias;
	int startLine = 0;
	int startColumn = 0;
	int endLine = 0;
	int endColumn = 0;
	NodeType type = NodeType::Function;
	QString comment;
	std::vector<CodeNode> children;
};

struct TaskItem
{
	QString description;
	int startLine = 0;
};

struct Error
{
	QString message;
	int startLine = 0;
	int startColumn = 0;
};

struct Result
{
	CodeNode root;
	std::vector<Error> errors;
	std::vector<TaskItem> tasks;
};

struct ParserSettings
{
	int maxParametersLength = 25;
	bool hideAnonymousFunctions = false;
	bool scriptStripEnabled = true;
	QStringList scriptStripExtensions { "htm", "html", "aspx", "asp", "ascx", "master", "cshtml" };
	bool fixAspNetTags = true;
	QStringList fixAspNetTagsExtensions { "asp", "aspx", "ascx", "master" };
	bool fixRazorSyntax = true;
	QStringList fixRazorSyntaxExtensions { "cshtml" };
	QStringList toDoKeywords { "todo:", "to do:" };
};

// the extension of fileName chooses the clean up of script blocks, ASP.NET tags and Razor syntax
Result parse(QString code, const QString& fileName, const ParserSettings& settings);

// "BigMainFunc" -> Big, Main, Func
QStringList splitFunctionName(const QString& name);
// how many parts of test start with a part of input; 0 when one of input's has no match
int compareEntities(const QStringList& input, const QStringList& test);
// "expectedAFoo" -> "expected A Foo"
QString splitWordsByCamelCase(const QString& s);
// a comment as the text of a tool tip: XML documentation comments are laid out
QString formatComment(const QString& comment);

}
