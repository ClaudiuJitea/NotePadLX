// The structure of a JavaScript source. From JavaScript Map Parser 4.2 (JsParser.Core), Copyright (C) 2016 by Oleksandr
// Boiko, MIT license (see LICENSE). A rewrite in C++ of JavaScriptStructureParserV2, CodeTransformer, CommentsAgregator,
// TaskListAggregator, NodesPostProcessor, SearchHelper and CommentTipFormatter, which gives upstream's results on
// all of upstream's test files (jQuery and AngularJS among them).
//
// NPLX: upstream parses ECMAScript 5 with a copy of Jint.Parser (Esprima). The parser here is new and knows the
//       current language (classes, arrow functions, modules, templates, destructuring, async...), so that such files
//       give a tree and not a syntax error. It reports syntax errors with Esprima's messages; the extra restrictions
//       of strict mode are not checked.
// NPLX: in the tree, a class is an object node with its methods, and an arrow function is a function named as a
//       function expression is.

#include "JsStructure.h"

#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

#include <memory>

namespace js
{
namespace
{

// ---------------------------------------------------------------------------------------------------------- parser

enum class Kind
{
	// statements
	FunctionDeclaration, VariableDeclaration, ExpressionStatement, Return, Block, If, Try, Switch, ClassDeclaration, OtherStatement,
	// expressions
	Function, Class, Binary, Logical, Call, Unary, Object, Assignment, Identifier, Literal, Member, Array, New, OtherExpression
};

struct Pos
{
	int line = 0;
	int column = 0;
};

struct Node;
using NodePtr = std::unique_ptr<Node>;

// one structure for every syntax node; list and the others hold what the structure walk needs:
//   Function: name (empty: none), params, list = body statements (or one expression, for an arrow function)
//   VariableDeclaration: list = id, init, id, init... (init may be null)
//   Binary, Logical, Assignment: list = left, right; Call, New: list = callee, arguments...; Unary: argument
//   Object, Class: list = key, value, key, value... (key may be null)
//   Member: list = object, property; Array: elements (may be null); If: test, consequent, alternate
//   Try: block, handler block, finalizer; Switch: discriminant, statements...
struct Node
{
	Kind kind;
	QString name;
	QStringList params;
	std::vector<NodePtr> list;
	Pos start;
	Pos end;
	bool parenthesized = false;
};

struct Comment
{
	QString text;
	int startLine = 0;
	int endLine = 0;
	bool processed = false;
};

struct ParseError
{
	QString message;
	int line;
	int column;
};

enum class Tok { End, Identifier, Keyword, Punctuator, String, Number, Template, PrivateName };

struct Token
{
	Tok type = Tok::End;
	int start = 0;
	int end = 0;
	int line = 1;       // of the start
	int lineStart = 0;
	int endLine = 1;    // templates and continued strings take several lines
	int endLineStart = 0;
	bool newLineBefore = false;
	QString text;       // identifiers, keywords and punctuators
};

const QSet<QString>& keywords()
{
	static const QSet<QString> k { "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do", "else",
		"enum", "export", "extends", "finally", "for", "function", "if", "import", "in", "instanceof", "new", "return", "super", "switch",
		"this", "throw", "try", "typeof", "var", "void", "while", "with", "null", "true", "false" };
	return k;
}

bool isLineEnd(QChar c) { return c == '\n' || c == '\r' || c == QChar(0x2028) || c == QChar(0x2029); }
bool isSpace(QChar c) { return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == QChar(0xFEFF) || (c.unicode() >= 0x80 && c.isSpace() && !isLineEnd(c)); }
bool isIdStart(QChar c) { return c.isLetter() || c == '$' || c == '_' || c == '\\' || c.isSurrogate(); }
bool isIdPart(QChar c) { return isIdStart(c) || c.isDigit() || (c.unicode() >= 0x80 && (c.isMark() || c == QChar(0x200C) || c == QChar(0x200D) || c.category() == QChar::Punctuation_Connector)); }

class Parser
{
public:
	explicit Parser(const QString& source) : _s(source) {}

	std::vector<Comment> comments;

	std::vector<NodePtr> program()
	{
		if (_s.startsWith(QLatin1String("#!")))
			while (_scan.pos < _s.size() && !isLineEnd(_s[_scan.pos]))
				++_scan.pos;
		next();
		std::vector<NodePtr> body;
		while (_look.type != Tok::End)
			body.push_back(statement());
		return body;
	}

private:
	struct Scanner { int pos = 0; int line = 1; int lineStart = 0; };

	const QString& _s;
	Scanner _scan;       // after _look
	Token _look;
	Token _last;         // the last token consumed
	int _lastCommentStart = -1;
	int _depth = 0;
	bool _allowIn = true;
	// the function being parsed
	bool _inFunction = false;
	bool _inAsync = false;
	bool _inGenerator = false;
	bool _inIteration = false;
	bool _inSwitch = false;
	bool _staticBlock = false;
	QStringList _labels;

	struct Nesting
	{
		explicit Nesting(Parser& p) : parser(p)
		{
			if (++parser._depth > 2000)
			{
				--parser._depth;
				parser.error(QStringLiteral("Too much nesting"), parser._look);
			}
		}
		~Nesting() { --parser._depth; }
		Parser& parser;
	};

	template <typename T> struct Restore
	{
		Restore(T& variable, T value) : v(variable), old(variable) { v = value; }
		~Restore() { v = old; }
		T& v;
		T old;
	};

	// ---- errors

	[[noreturn]] void error(const QString& message, const Token& t) const
	{
		throw ParseError { QStringLiteral("Line %1: %2").arg(t.line).arg(message), t.line, t.start - t.lineStart + 1 };
	}
	[[noreturn]] void illegal() const
	{
		throw ParseError { QStringLiteral("Line %1: Unexpected token ILLEGAL").arg(_scan.line), _scan.line, _scan.pos - _scan.lineStart + 1 };
	}
	[[noreturn]] void unexpected(const Token& t) const
	{
		switch (t.type)
		{
			case Tok::End: error(QStringLiteral("Unexpected end of input"), t);
			case Tok::Number: error(QStringLiteral("Unexpected number"), t);
			case Tok::String: case Tok::Template: error(QStringLiteral("Unexpected string"), t);
			case Tok::Identifier: case Tok::PrivateName: error(QStringLiteral("Unexpected identifier"), t);
			case Tok::Keyword: if (t.text == QLatin1String("enum")) error(QStringLiteral("Unexpected reserved word"), t); break;
			case Tok::Punctuator: break;
		}
		error(QStringLiteral("Unexpected token ") + t.text, t);
	}

	// ---- scanner

	QChar at(int i) const { return i < _s.size() ? _s[i] : QChar(); }

	void newLine() // at a line end: past it
	{
		if (_s[_scan.pos] == '\r' && at(_scan.pos + 1) == '\n')
			++_scan.pos;
		++_scan.pos;
		++_scan.line;
		_scan.lineStart = _scan.pos;
	}

	void addComment(int start, const QString& text, int startLine)
	{
		if (start <= _lastCommentStart) // scanned twice
			return;
		_lastCommentStart = start;
		comments.push_back({ text, startLine, _scan.line });
	}

	void lineComment(int length)
	{
		const int start = _scan.pos;
		while (_scan.pos < _s.size() && !isLineEnd(_s[_scan.pos]))
			++_scan.pos;
		addComment(start, _s.mid(start + length, _scan.pos - start - length), _scan.line);
	}

	// true when a line end was skipped
	bool skipSpaces()
	{
		bool lineEnd = _scan.pos == 0;
		while (_scan.pos < _s.size())
		{
			const QChar c = _s[_scan.pos];
			if (isLineEnd(c))
			{
				newLine();
				lineEnd = true;
			}
			else if (isSpace(c))
				++_scan.pos;
			else if (c == '/' && at(_scan.pos + 1) == '/')
				lineComment(2);
			else if (c == '/' && at(_scan.pos + 1) == '*')
			{
				const int start = _scan.pos;
				const int startLine = _scan.line;
				_scan.pos += 2;
				while (!(at(_scan.pos) == '*' && at(_scan.pos + 1) == '/'))
				{
					if (_scan.pos >= _s.size())
						illegal();
					if (isLineEnd(_s[_scan.pos]))
					{
						newLine();
						lineEnd = true;
					}
					else
						++_scan.pos;
				}
				_scan.pos += 2;
				addComment(start, _s.mid(start + 2, _scan.pos - start - 4), startLine);
			}
			else if (c == '<' && QStringView(_s).mid(_scan.pos, 4) == QLatin1String("<!--"))
				lineComment(4);
			else if (c == '-' && lineEnd && QStringView(_s).mid(_scan.pos, 3) == QLatin1String("-->"))
				lineComment(3);
			else
				break;
		}
		return lineEnd;
	}

	void scanNumber()
	{
		const QChar c2 = at(_scan.pos + 1).toLower();
		if (_s[_scan.pos] == '0' && (c2 == 'x' || c2 == 'b' || c2 == 'o'))
		{
			_scan.pos += 2;
			const int digits = _scan.pos;
			while (at(_scan.pos).isLetterOrNumber() || at(_scan.pos) == '_')
				++_scan.pos;
			if (_scan.pos == digits)
				illegal();
			return;
		}
		const auto digits = [this] { while (at(_scan.pos).isDigit() || at(_scan.pos) == '_') ++_scan.pos; };
		digits();
		if (at(_scan.pos) == '.')
		{
			++_scan.pos;
			digits();
		}
		if (at(_scan.pos).toLower() == 'e')
		{
			++_scan.pos;
			if (at(_scan.pos) == '+' || at(_scan.pos) == '-')
				++_scan.pos;
			if (!at(_scan.pos).isDigit())
				illegal();
			digits();
		}
		if (at(_scan.pos) == 'n')
			++_scan.pos;
		if (_scan.pos < _s.size() && isIdStart(_s[_scan.pos]))
			illegal();
	}

	void scanString()
	{
		const QChar quote = _s[_scan.pos++];
		while (true)
		{
			if (_scan.pos >= _s.size())
				illegal();
			const QChar c = _s[_scan.pos];
			if (c == quote)
			{
				++_scan.pos;
				return;
			}
			if (c == '\\' && _scan.pos + 1 < _s.size())
			{
				++_scan.pos;
				if (isLineEnd(_s[_scan.pos]))
					newLine();
				else
					++_scan.pos;
			}
			else if (c == '\n' || c == '\r')
				illegal();
			else
				++_scan.pos;
		}
	}

	void scanPunctuator()
	{
		static const char* const list[] = { ">>>=", "...", "===", "!==", ">>>", "<<=", ">>=", "**=", "&&=", "||=", "\?\?=", "=>", "==", "!=", "<=", ">=",
			"&&", "||", "\?\?", "?.", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "**", "{", "}", "(", ")", "[", "]", ";", ",",
			"<", ">", "+", "-", "*", "/", "%", "&", "|", "^", "!", "~", "?", ":", "=", ".", "@" };
		const QStringView rest = QStringView(_s).mid(_scan.pos, 4);
		for (const char* p : list)
			if (rest.startsWith(QLatin1String(p)))
			{
				if (rest.startsWith(QLatin1String("?.")) && at(_scan.pos + 2).isDigit() && QLatin1String(p) == QLatin1String("?.")) // a?.5:b
					continue;
				_look.text = QString::fromLatin1(p);
				_scan.pos += static_cast<int>(_look.text.size());
				return;
			}
		illegal();
	}

	void scan()
	{
		_look = Token {};
		_look.newLineBefore = skipSpaces();
		_look.start = _scan.pos;
		_look.line = _scan.line;
		_look.lineStart = _scan.lineStart;
		if (_scan.pos < _s.size())
		{
			const QChar c = _s[_scan.pos];
			if (isIdStart(c) || (c == '#' && isIdStart(at(_scan.pos + 1))))
			{
				++_scan.pos;
				while (_scan.pos < _s.size() && (isIdPart(_s[_scan.pos]) || (_s[_scan.pos] == '{' && _s[_scan.pos - 1] == 'u' && at(_scan.pos - 2) == '\\') ||
						(_s[_scan.pos] == '}' && _s.lastIndexOf(QLatin1String("\\u{"), _scan.pos) > _look.start - 1)))
					++_scan.pos;
				_look.text = _s.mid(_look.start, _scan.pos - _look.start);
				_look.type = c == '#' ? Tok::PrivateName : keywords().contains(_look.text) ? Tok::Keyword : Tok::Identifier;
			}
			else if (c.isDigit() || (c == '.' && at(_scan.pos + 1).isDigit()))
			{
				scanNumber();
				_look.type = Tok::Number;
			}
			else if (c == '"' || c == '\'')
			{
				scanString();
				_look.type = Tok::String;
			}
			else if (c == '`') // the parser scans the rest: it holds expressions
			{
				++_scan.pos;
				_look.type = Tok::Template;
			}
			else
			{
				_look.type = Tok::Punctuator;
				scanPunctuator();
			}
		}
		_look.end = _scan.pos;
		_look.endLine = _scan.line;
		_look.endLineStart = _scan.lineStart;
	}

	Token next()
	{
		_last = _look;
		scan();
		return _last;
	}

	// ---- helpers

	bool is(const char* punctuator) const { return _look.type == Tok::Punctuator && _look.text == QLatin1String(punctuator); }
	bool isWord(const char* word) const { return (_look.type == Tok::Keyword || _look.type == Tok::Identifier) && _look.text == QLatin1String(word); }
	bool isName() const { return _look.type == Tok::Identifier || _look.type == Tok::Keyword; }

	bool take(const char* punctuator)
	{
		if (!is(punctuator))
			return false;
		next();
		return true;
	}
	void expect(const char* punctuator)
	{
		if (!take(punctuator))
			unexpected(_look);
	}
	bool takeWord(const char* word)
	{
		if (!isWord(word))
			return false;
		next();
		return true;
	}
	void expectWord(const char* word)
	{
		if (!takeWord(word))
			unexpected(_look);
	}
	void semicolon()
	{
		if (take(";") || _look.newLineBefore || is("}") || _look.type == Tok::End)
			return;
		unexpected(_look);
	}

	struct State { Scanner scan; Token look; Token last; };
	State save() const { return { _scan, _look, _last }; }
	void restore(const State& s) { _scan = s.scan; _look = s.look; _last = s.last; }

	// the token after _look
	Token peek()
	{
		const State s = save();
		next();
		const Token t = _look;
		restore(s);
		return t;
	}

	NodePtr node(Kind kind, Pos start) const
	{
		auto n = std::make_unique<Node>();
		n->kind = kind;
		n->start = start;
		return n;
	}
	Pos here() const { return { _look.line, _look.start - _look.lineStart }; }
	NodePtr end(NodePtr n) const
	{
		n->end = { _last.endLine, _last.end - _last.endLineStart };
		return n;
	}

	// ---- statements

	std::vector<NodePtr> block()
	{
		expect("{");
		std::vector<NodePtr> list;
		while (!is("}"))
			list.push_back(statement());
		next();
		return list;
	}
	NodePtr blockStatement()
	{
		NodePtr n = node(Kind::Block, here());
		n->list = block();
		return end(std::move(n));
	}
	NodePtr other(Pos start) const { return end(node(Kind::OtherStatement, start)); }

	NodePtr loopBody()
	{
		Restore<bool> iteration(_inIteration, true);
		return statement();
	}

	NodePtr statement()
	{
		Nesting nesting(*this);
		const Pos start = here();
		if (_look.type == Tok::Punctuator)
		{
			if (is("{"))
				return blockStatement();
			if (take(";"))
				return other(start);
			if (is("@"))
				decorators();
		}
		if (_look.type == Tok::Keyword)
		{
			const QString word = _look.text;
			if (word == QLatin1String("function"))
				return function(true, false, start);
			if (word == QLatin1String("var") || word == QLatin1String("const"))
			{
				NodePtr n = variables();
				semicolon();
				return end(std::move(n));
			}
			if (word == QLatin1String("class"))
				return classNode(true);
			if (word == QLatin1String("if"))
			{
				next();
				NodePtr n = node(Kind::If, start);
				expect("(");
				n->list.push_back(expression());
				expect(")");
				n->list.push_back(statement());
				if (takeWord("else"))
					n->list.push_back(statement());
				return end(std::move(n));
			}
			if (word == QLatin1String("return"))
			{
				if (!_inFunction)
				{
					next();
					error(QStringLiteral("Illegal return statement"), _look);
				}
				next();
				NodePtr n = node(Kind::Return, start);
				if (!is(";") && !is("}") && !_look.newLineBefore && _look.type != Tok::End)
					n->list.push_back(expression());
				semicolon();
				return end(std::move(n));
			}
			if (word == QLatin1String("for"))
				return forStatement(start);
			if (word == QLatin1String("while") || word == QLatin1String("with"))
			{
				next();
				expect("(");
				expression();
				expect(")");
				if (word == QLatin1String("while"))
					loopBody();
				else
					statement();
				return other(start);
			}
			if (word == QLatin1String("do"))
			{
				next();
				loopBody();
				expectWord("while");
				expect("(");
				expression();
				expect(")");
				take(";");
				return other(start);
			}
			if (word == QLatin1String("break") || word == QLatin1String("continue"))
			{
				const bool isBreak = word == QLatin1String("break");
				next();
				if (_look.type == Tok::Identifier && !_look.newLineBefore)
				{
					if (!_labels.contains(_look.text))
						error(QStringLiteral("Undefined label \"%1\"").arg(_look.text), _look);
					next();
				}
				else if (!_inIteration && !(isBreak && _inSwitch))
					error(isBreak ? QStringLiteral("Illegal break statement") : QStringLiteral("Illegal continue statement"), _look);
				semicolon();
				return other(start);
			}
			if (word == QLatin1String("throw"))
			{
				next();
				if (_look.newLineBefore)
					error(QStringLiteral("Illegal newline after throw"), _look);
				expression();
				semicolon();
				return other(start);
			}
			if (word == QLatin1String("try"))
			{
				next();
				NodePtr n = node(Kind::Try, start);
				n->list.push_back(blockStatement());
				bool handled = false;
				if (takeWord("catch"))
				{
					handled = true;
					if (take("("))
					{
						pattern();
						expect(")");
					}
					n->list.push_back(blockStatement());
				}
				if (takeWord("finally"))
				{
					handled = true;
					// upstream visits the finalizer before the handlers
					n->list.insert(n->list.begin() + 1, blockStatement());
				}
				if (!handled)
					error(QStringLiteral("Missing catch or finally after try"), _look);
				return end(std::move(n));
			}
			if (word == QLatin1String("switch"))
				return switchStatement(start);
			if (word == QLatin1String("debugger"))
			{
				next();
				semicolon();
				return other(start);
			}
			if (word == QLatin1String("export"))
				return exportStatement(start);
			if (word == QLatin1String("import"))
			{
				const Token after = peek();
				if (!(after.type == Tok::Punctuator && (after.text == QLatin1String("(") || after.text == QLatin1String("."))))
					return importStatement(start);
			}
		}
		if (_look.type == Tok::Identifier)
		{
			const Token after = peek();
			if (_look.text == QLatin1String("let") && (after.type == Tok::Identifier || (after.type == Tok::Punctuator && (after.text == QLatin1String("[") || after.text == QLatin1String("{")))))
			{
				NodePtr n = variables();
				semicolon();
				return end(std::move(n));
			}
			if (_look.text == QLatin1String("async") && after.type == Tok::Keyword && after.text == QLatin1String("function") && !after.newLineBefore)
			{
				next();
				return function(true, true, start);
			}
			if (after.type == Tok::Punctuator && after.text == QLatin1String(":"))
			{
				const QString label = _look.text;
				if (_labels.contains(label))
				{
					next();
					error(QStringLiteral("Label \"%1\" has already been declared").arg(label), _look);
				}
				next();
				next();
				_labels.push_back(label);
				statement();
				_labels.removeLast();
				return other(start);
			}
		}
		NodePtr n = node(Kind::ExpressionStatement, start);
		n->list.push_back(expression());
		semicolon();
		return end(std::move(n));
	}

	NodePtr variables()
	{
		NodePtr n = node(Kind::VariableDeclaration, here());
		next();
		do
		{
			n->list.push_back(pattern());
			n->list.push_back(take("=") ? assignment() : nullptr);
		} while (take(","));
		return end(std::move(n));
	}

	NodePtr forStatement(Pos start)
	{
		next();
		takeWord("await");
		expect("(");
		{
			Restore<bool> noIn(_allowIn, false);
			if (isWord("var") || isWord("const") || (isWord("let") && peek().type != Tok::Keyword))
				variables();
			else if (!is(";"))
				expression();
		}
		if (takeWord("in"))
			expression();
		else if (takeWord("of"))
			assignment();
		else
		{
			expect(";");
			if (!is(";"))
				expression();
			expect(";");
			if (!is(")"))
				expression();
		}
		expect(")");
		loopBody();
		return other(start);
	}

	NodePtr switchStatement(Pos start)
	{
		next();
		NodePtr n = node(Kind::Switch, start);
		expect("(");
		n->list.push_back(expression());
		expect(")");
		expect("{");
		Restore<bool> inSwitch(_inSwitch, true);
		bool hasDefault = false;
		while (!is("}"))
		{
			if (takeWord("default"))
			{
				if (hasDefault)
					error(QStringLiteral("More than one default clause in switch statement"), _look);
				hasDefault = true;
			}
			else
			{
				expectWord("case");
				expression();
			}
			expect(":");
			while (!is("}") && !isWord("case") && !isWord("default"))
				n->list.push_back(statement());
		}
		next();
		return end(std::move(n));
	}

	void moduleNames() // { a as b, "c" as d }
	{
		expect("{");
		while (!is("}"))
		{
			if (!isName() && _look.type != Tok::String)
				unexpected(_look);
			next();
			if (takeWord("as"))
			{
				if (!isName() && _look.type != Tok::String)
					unexpected(_look);
				next();
			}
			if (!is("}"))
				expect(",");
		}
		next();
	}
	void moduleSource()
	{
		if (_look.type != Tok::String)
			unexpected(_look);
		next();
		if ((isWord("with") || (isWord("assert") && !_look.newLineBefore)) && peek().text == QLatin1String("{"))
		{
			next();
			primary();
		}
	}

	NodePtr importStatement(Pos start)
	{
		next();
		if (_look.type != Tok::String)
		{
			while (!isWord("from"))
			{
				if (is("{"))
					moduleNames();
				else if (take("*"))
				{
					expectWord("as");
					identifier();
				}
				else
					identifier();
				if (!isWord("from"))
					expect(",");
			}
			next();
		}
		moduleSource();
		semicolon();
		return other(start);
	}

	NodePtr exportStatement(Pos start)
	{
		next();
		if (takeWord("default"))
		{
			const bool async = isWord("async") && peek().text == QLatin1String("function");
			if (isWord("function") || async)
			{
				const Pos at = here();
				if (async)
					next();
				return function(false, async, at, QStringLiteral("default"));
			}
			if (is("@"))
				decorators();
			if (isWord("class"))
				return classNode(false, QStringLiteral("default"));
			// a value: named "default" as a property would be
			NodePtr n = node(Kind::VariableDeclaration, start);
			NodePtr id = node(Kind::Identifier, start);
			id->name = QStringLiteral("default");
			n->list.push_back(std::move(id));
			n->list.push_back(assignment());
			semicolon();
			return end(std::move(n));
		}
		if (take("*"))
		{
			if (takeWord("as"))
				next();
			expectWord("from");
			moduleSource();
			semicolon();
			return other(start);
		}
		if (is("{"))
		{
			moduleNames();
			if (takeWord("from"))
				moduleSource();
			semicolon();
			return other(start);
		}
		return statement();
	}

	// ---- functions and classes

	QString identifier()
	{
		if (_look.type != Tok::Identifier)
			unexpected(_look);
		return next().text;
	}

	// a name or a destructuring pattern
	NodePtr pattern()
	{
		const Pos start = here();
		if (is("{"))
		{
			next();
			while (!is("}"))
			{
				if (take("..."))
					pattern();
				else
				{
					const bool simple = _look.type == Tok::Identifier;
					propertyKey();
					if (take(":"))
						pattern();
					else if (!simple)
						unexpected(_look);
					if (take("="))
						assignment();
				}
				if (!is("}"))
					expect(",");
			}
			next();
			return end(node(Kind::OtherExpression, start));
		}
		if (is("["))
		{
			next();
			while (!is("]"))
			{
				if (take(","))
					continue;
				take("...");
				pattern();
				if (take("="))
					assignment();
				if (!is("]"))
					expect(",");
			}
			next();
			return end(node(Kind::OtherExpression, start));
		}
		NodePtr n = node(Kind::Identifier, start);
		n->name = identifier();
		return end(std::move(n));
	}

	// after "(": the names of the parameters, as written, up to and with ")"
	QStringList parameters()
	{
		QStringList list;
		Restore<bool> in(_allowIn, true);
		while (!is(")"))
		{
			const int start = _look.start;
			if (is("@"))
				decorators();
			take("...");
			pattern();
			list.push_back(_s.mid(start, _last.end - start).simplified());
			if (take("="))
				assignment();
			if (!is(")"))
				expect(",");
		}
		next();
		return list;
	}

	std::vector<NodePtr> functionBody(bool async, bool generator)
	{
		Restore<bool> f(_inFunction, true), a(_inAsync, async), g(_inGenerator, generator), i(_inIteration, false), s(_inSwitch, false), in(_allowIn, true);
		Restore<QStringList> labels(_labels, {});
		return block();
	}

	// at "function"
	NodePtr function(bool declaration, bool async, Pos start, const QString& defaultName = {})
	{
		next();
		const bool generator = take("*");
		NodePtr n = node(declaration || !defaultName.isEmpty() ? Kind::FunctionDeclaration : Kind::Function, start);
		if (_look.type == Tok::Identifier)
			n->name = next().text;
		else if (declaration)
			unexpected(_look);
		else
			n->name = defaultName;
		expect("(");
		{
			Restore<bool> a(_inAsync, async), g(_inGenerator, generator);
			n->params = parameters();
		}
		n->list = functionBody(async, generator);
		return end(std::move(n));
	}

	// "(params) { body }" of a method
	NodePtr method(Pos start, bool async, bool generator)
	{
		NodePtr n = node(Kind::Function, start);
		expect("(");
		{
			Restore<bool> a(_inAsync, async), g(_inGenerator, generator);
			n->params = parameters();
		}
		n->list = functionBody(async, generator);
		return end(std::move(n));
	}

	NodePtr arrowBody(NodePtr n, bool async)
	{
		expect("=>");
		if (is("{"))
			n->list = functionBody(async, false);
		else
		{
			Restore<bool> f(_inFunction, true), a(_inAsync, async), g(_inGenerator, false);
			n->list.push_back(assignment());
		}
		return end(std::move(n));
	}

	// an arrow function at _look, else nullptr with nothing consumed
	NodePtr arrowFunction()
	{
		if (_look.type != Tok::Identifier && !is("("))
			return nullptr;
		const State state = save();
		const Pos start = here();
		bool async = false;
		if (_look.type == Tok::Identifier)
		{
			const Token after = peek();
			if (_look.text == QLatin1String("async") && !after.newLineBefore &&
				(after.type == Tok::Identifier || (after.type == Tok::Punctuator && after.text == QLatin1String("("))))
			{
				async = true;
				next();
			}
			else if (!(after.type == Tok::Punctuator && after.text == QLatin1String("=>")))
				return nullptr;
		}
		NodePtr n = node(Kind::Function, start);
		if (_look.type == Tok::Identifier)
		{
			n->params.push_back(next().text);
			if (!is("=>"))
			{
				restore(state);
				return nullptr;
			}
			return arrowBody(std::move(n), async);
		}
		// "(" can also start an expression: a quick look at the next token avoids most of the failed tries
		const Token inner = peek();
		if (!(inner.type == Tok::Identifier || (inner.type == Tok::Punctuator && (inner.text == QLatin1String(")") || inner.text == QLatin1String("...") ||
				inner.text == QLatin1String("{") || inner.text == QLatin1String("[")))))
		{
			restore(state);
			return nullptr;
		}
		try
		{
			next();
			n->params = parameters();
		}
		catch (const ParseError&)
		{
			restore(state);
			return nullptr;
		}
		if (!is("=>") || _look.newLineBefore)
		{
			restore(state);
			return nullptr;
		}
		return arrowBody(std::move(n), async);
	}

	void decorators()
	{
		while (take("@"))
			leftHandSide(true);
	}

	// consumes the key of a property; the node for the structure walk
	NodePtr propertyKey()
	{
		const Pos start = here();
		if (take("["))
		{
			Restore<bool> in(_allowIn, true);
			NodePtr n = assignment();
			expect("]");
			return n;
		}
		if (_look.type == Tok::String || _look.type == Tok::Number)
		{
			NodePtr n = node(Kind::Literal, start);
			n->name = _s.mid(_look.start, _look.end - _look.start);
			next();
			return end(std::move(n));
		}
		if (!isName() && _look.type != Tok::PrivateName)
			unexpected(_look);
		NodePtr n = node(Kind::Identifier, start);
		n->name = next().text;
		return end(std::move(n));
	}

	// is the word at _look a modifier of the property (get, set, async, static...) and not its name?
	bool modifier(const char* word)
	{
		if (!isWord(word))
			return false;
		const Token after = peek();
		if (after.type == Tok::End)
			return false;
		if (after.type != Tok::Punctuator)
			return !after.newLineBefore || QLatin1String(word) != QLatin1String("async");
		return after.text == QLatin1String("[") || after.text == QLatin1String("*") || (after.text == QLatin1String("{") && QLatin1String(word) == QLatin1String("static"));
	}

	// one method or accessor; nullptr when it is not one and only the key was consumed
	NodePtr methodOf(NodePtr& key)
	{
		const Pos start = here();
		bool async = false, generator = false, accessor = false;
		if (modifier("async"))
		{
			next();
			async = true;
		}
		if (take("*"))
			generator = true;
		if (!async && !generator && (modifier("get") || modifier("set")) && peek().text != QLatin1String("*"))
		{
			next();
			accessor = true;
		}
		key = propertyKey();
		if (is("("))
			return method(start, async, generator);
		if (async || generator || accessor)
			unexpected(_look);
		return nullptr;
	}

	NodePtr classNode(bool declaration, const QString& defaultName = {})
	{
		NodePtr n = node(declaration || !defaultName.isEmpty() ? Kind::ClassDeclaration : Kind::Class, here());
		next();
		if (_look.type == Tok::Identifier)
			n->name = next().text;
		else if (declaration)
			unexpected(_look);
		else
			n->name = defaultName;
		if (takeWord("extends"))
			leftHandSide(true);
		expect("{");
		while (!is("}"))
		{
			if (take(";"))
				continue;
			if (is("@"))
				decorators();
			if (modifier("static"))
			{
				next();
				if (is("{"))
				{
					functionBody(false, false);
					continue;
				}
			}
			if (modifier("accessor"))
				next();
			NodePtr key;
			NodePtr value = methodOf(key);
			if (!value)
			{
				if (take("="))
				{
					Restore<bool> f(_inFunction, true), in(_allowIn, true);
					value = assignment();
				}
				semicolon();
			}
			n->list.push_back(std::move(key));
			n->list.push_back(std::move(value));
		}
		next();
		return end(std::move(n));
	}

	// ---- expressions

	NodePtr expression()
	{
		const Pos start = here();
		NodePtr n = assignment();
		if (!is(","))
			return n;
		while (take(","))
			assignment();
		return end(node(Kind::OtherExpression, start)); // a sequence: upstream does not look into it
	}

	static bool isAssignment(const Token& t)
	{
		static const QSet<QString> ops { "=", "*=", "/=", "%=", "+=", "-=", "<<=", ">>=", ">>>=", "&=", "^=", "|=", "**=", "&&=", "||=", "\?\?=" };
		return t.type == Tok::Punctuator && ops.contains(t.text);
	}

	NodePtr assignment()
	{
		Nesting nesting(*this);
		const Pos start = here();
		if (NodePtr arrow = arrowFunction())
			return arrow;
		if (_inGenerator && isWord("yield"))
		{
			next();
			NodePtr n = node(Kind::Unary, start);
			if (!_look.newLineBefore && !is(")") && !is("]") && !is("}") && !is(",") && !is(";") && !is(":") && _look.type != Tok::End && !isWord("in"))
			{
				take("*");
				n->list.push_back(assignment());
			}
			return end(std::move(n));
		}
		NodePtr left = conditional();
		if (!isAssignment(_look))
			return left;
		if (left->kind != Kind::Identifier && left->kind != Kind::Member && !((left->kind == Kind::Object || left->kind == Kind::Array) && !left->parenthesized && is("=")))
			error(QStringLiteral("Invalid left-hand side in assignment"), _look);
		if (left->kind == Kind::Object || left->kind == Kind::Array) // a destructuring pattern, not a value
			left = node(Kind::OtherExpression, start);
		next();
		NodePtr n = node(Kind::Assignment, start);
		n->list.push_back(std::move(left));
		n->list.push_back(assignment());
		return end(std::move(n));
	}

	NodePtr conditional()
	{
		const Pos start = here();
		NodePtr n = binary(0);
		if (!take("?"))
			return n;
		{
			Restore<bool> in(_allowIn, true);
			assignment();
		}
		expect(":");
		assignment();
		return end(node(Kind::OtherExpression, start)); // upstream does not look into it
	}

	int precedence(const Token& t) const
	{
		if (t.type == Tok::Keyword)
			return t.text == QLatin1String("instanceof") || (t.text == QLatin1String("in") && _allowIn) ? 7 : 0;
		if (t.type != Tok::Punctuator)
			return 0;
		static const QHash<QString, int> p { { "\?\?", 1 }, { "||", 1 }, { "&&", 2 }, { "|", 3 }, { "^", 4 }, { "&", 5 }, { "==", 6 }, { "!=", 6 }, { "===", 6 }, { "!==", 6 },
			{ "<", 7 }, { ">", 7 }, { "<=", 7 }, { ">=", 7 }, { "<<", 8 }, { ">>", 8 }, { ">>>", 8 }, { "+", 9 }, { "-", 9 }, { "*", 11 }, { "/", 11 }, { "%", 11 }, { "**", 12 } };
		return p.value(t.text, 0);
	}

	NodePtr binary(int minimum)
	{
		const Pos start = here();
		NodePtr left;
		if (_look.type == Tok::PrivateName) // #x in object
		{
			left = node(Kind::Identifier, start);
			left->name = next().text;
			if (!isWord("in"))
				unexpected(_look);
		}
		else
			left = unary();
		while (true)
		{
			const int p = precedence(_look);
			if (p == 0 || p <= minimum)
				return left;
			const QString op = next().text;
			NodePtr n = node(p <= 2 ? Kind::Logical : Kind::Binary, start);
			n->list.push_back(std::move(left));
			{
				Nesting nesting(*this);
				n->list.push_back(binary(op == QLatin1String("**") ? p - 1 : p));
			}
			left = end(std::move(n));
		}
	}

	bool awaitHere()
	{
		if (!isWord("await"))
			return false;
		if (_inAsync)
			return true;
		if (_inFunction)
			return false;
		const Token after = peek(); // a module can await outside functions
		return !after.newLineBefore && (after.type == Tok::Identifier || after.type == Tok::String || after.type == Tok::Template ||
			(after.type == Tok::Keyword && after.text != QLatin1String("in") && after.text != QLatin1String("instanceof")));
	}

	NodePtr unary()
	{
		Nesting nesting(*this);
		const Pos start = here();
		if (is("+") || is("-") || is("~") || is("!") || is("++") || is("--") || (_look.type == Tok::Keyword && (isWord("typeof") || isWord("void") || isWord("delete"))) || awaitHere())
		{
			const bool update = is("++") || is("--");
			next();
			NodePtr n = node(Kind::Unary, start);
			n->list.push_back(unary());
			if (update && n->list[0]->kind != Kind::Identifier && n->list[0]->kind != Kind::Member)
				error(QStringLiteral("Invalid left-hand side in assignment"), _look);
			return end(std::move(n));
		}
		NodePtr n = leftHandSide(true);
		if ((is("++") || is("--")) && !_look.newLineBefore)
		{
			if (n->kind != Kind::Identifier && n->kind != Kind::Member)
				error(QStringLiteral("Invalid left-hand side in assignment"), _look);
			next();
			NodePtr u = node(Kind::Unary, start);
			u->list.push_back(std::move(n));
			return end(std::move(u));
		}
		return n;
	}

	void arguments(Node& call)
	{
		expect("(");
		Restore<bool> in(_allowIn, true);
		while (!is(")"))
		{
			take("...");
			call.list.push_back(assignment());
			if (!is(")"))
				expect(",");
		}
		next();
	}

	NodePtr newExpression()
	{
		Nesting nesting(*this);
		const Pos start = here();
		next();
		if (take(".")) // new.target
		{
			next();
			return end(node(Kind::OtherExpression, start));
		}
		NodePtr n = node(Kind::New, start);
		n->list.push_back(leftHandSide(false));
		if (is("("))
			arguments(*n);
		return end(std::move(n));
	}

	NodePtr leftHandSide(bool allowCall)
	{
		const Pos start = here();
		NodePtr n = _look.type == Tok::Keyword && isWord("new") ? newExpression() : primary();
		while (true)
		{
			if (is("(") && allowCall)
			{
				NodePtr call = node(Kind::Call, start);
				call->list.push_back(std::move(n));
				arguments(*call);
				n = end(std::move(call));
			}
			else if (is(".") || is("[") || is("?."))
			{
				const bool optional = is("?.");
				if (!is("["))
					next();
				if (optional && is("("))
					continue;
				NodePtr member = node(Kind::Member, start);
				member->list.push_back(std::move(n));
				if (take("["))
				{
					Restore<bool> in(_allowIn, true);
					member->list.push_back(expression());
					expect("]");
				}
				else
				{
					if (!isName() && _look.type != Tok::PrivateName)
						unexpected(_look);
					NodePtr property = node(Kind::Identifier, here());
					property->name = next().text;
					member->list.push_back(end(std::move(property)));
				}
				n = end(std::move(member));
			}
			else if (_look.type == Tok::Template) // tag`...`
			{
				NodePtr call = node(Kind::Call, start);
				call->list.push_back(std::move(n));
				call->list.push_back(templateLiteral());
				n = end(std::move(call));
			}
			else
				return n;
		}
	}

	NodePtr templateLiteral()
	{
		NodePtr n = node(Kind::Literal, here());
		const int start = _look.start;
		while (true)
		{
			if (_scan.pos >= _s.size())
				illegal();
			const QChar c = _s[_scan.pos];
			if (c == '`')
			{
				++_scan.pos;
				break;
			}
			if (c == '\\' && _scan.pos + 1 < _s.size() && !isLineEnd(_s[_scan.pos + 1]))
				_scan.pos += 2;
			else if (c == '$' && at(_scan.pos + 1) == '{')
			{
				_scan.pos += 2;
				Restore<bool> in(_allowIn, true);
				next();
				expression();
				if (!is("}"))
					unexpected(_look);
				_scan = { _look.end, _look.endLine, _look.endLineStart };
			}
			else if (isLineEnd(c))
				newLine();
			else
				++_scan.pos;
		}
		_look.end = _scan.pos;
		_look.endLine = _scan.line;
		_look.endLineStart = _scan.lineStart;
		n->name = _s.mid(start, _look.end - start);
		if (n->name.size() > 40)
			n->name = n->name.left(38).simplified() + QChar(0x2026) + '`';
		next();
		return end(std::move(n));
	}

	NodePtr regularExpression()
	{
		NodePtr n = node(Kind::Literal, here());
		_scan = { _look.start + 1, _look.line, _look.lineStart };
		bool inClass = false;
		while (true)
		{
			if (_scan.pos >= _s.size() || isLineEnd(_s[_scan.pos]))
				error(QStringLiteral("Invalid regular expression: missing /"), _look);
			const QChar c = _s[_scan.pos++];
			if (c == '\\' && _scan.pos < _s.size() && !isLineEnd(_s[_scan.pos]))
				++_scan.pos;
			else if (c == '[')
				inClass = true;
			else if (c == ']')
				inClass = false;
			else if (c == '/' && !inClass)
				break;
		}
		while (_scan.pos < _s.size() && isIdPart(_s[_scan.pos]))
			++_scan.pos;
		_look.end = _scan.pos;
		n->name = _s.mid(_look.start, _look.end - _look.start);
		next();
		return end(std::move(n));
	}

	NodePtr objectLiteral()
	{
		NodePtr n = node(Kind::Object, here());
		next();
		Restore<bool> in(_allowIn, true);
		while (!is("}"))
		{
			if (take("..."))
			{
				n->list.push_back(nullptr);
				n->list.push_back(assignment());
			}
			else
			{
				const bool simple = _look.type == Tok::Identifier;
				NodePtr key;
				NodePtr value = methodOf(key);
				if (!value)
				{
					if (take(":"))
						value = assignment();
					else if (!simple)
						unexpected(_look);
					else if (take("=")) // {a = 1} = object
						assignment();
				}
				n->list.push_back(std::move(key));
				n->list.push_back(std::move(value));
			}
			if (!is("}"))
				expect(",");
		}
		next();
		return end(std::move(n));
	}

	NodePtr primary()
	{
		const Pos start = here();
		switch (_look.type)
		{
			case Tok::String: case Tok::Number:
			{
				NodePtr n = node(Kind::Literal, start);
				n->name = _s.mid(_look.start, _look.end - _look.start);
				next();
				return end(std::move(n));
			}
			case Tok::Template:
				return templateLiteral();
			case Tok::Identifier:
			{
				if (_look.text == QLatin1String("async"))
				{
					const Token after = peek();
					if (after.type == Tok::Keyword && after.text == QLatin1String("function") && !after.newLineBefore)
					{
						next();
						return function(false, true, start);
					}
				}
				NodePtr n = node(Kind::Identifier, start);
				n->name = next().text;
				return end(std::move(n));
			}
			case Tok::Keyword:
				if (_look.text == QLatin1String("function"))
					return function(false, false, start);
				if (_look.text == QLatin1String("class"))
					return classNode(false);
				if (_look.text == QLatin1String("null") || _look.text == QLatin1String("true") || _look.text == QLatin1String("false"))
				{
					NodePtr n = node(Kind::Literal, start);
					n->name = next().text;
					return end(std::move(n));
				}
				if (_look.text == QLatin1String("this") || _look.text == QLatin1String("super") || _look.text == QLatin1String("import"))
				{
					next();
					return end(node(Kind::OtherExpression, start));
				}
				unexpected(_look);
			case Tok::Punctuator:
				if (is("("))
				{
					next();
					Restore<bool> in(_allowIn, true);
					NodePtr n = expression();
					expect(")");
					n->parenthesized = true;
					return n;
				}
				if (is("["))
				{
					next();
					Restore<bool> in(_allowIn, true);
					NodePtr n = node(Kind::Array, start);
					while (!is("]"))
					{
						if (take(","))
							continue;
						take("...");
						n->list.push_back(assignment());
						if (!is("]"))
							expect(",");
					}
					next();
					return end(std::move(n));
				}
				if (is("{"))
					return objectLiteral();
				if (is("/") || is("/="))
					return regularExpression();
				if (is("@"))
				{
					decorators();
					if (isWord("class"))
						return classNode(false);
				}
				unexpected(_look);
			default:
				unexpected(_look);
		}
	}
};

// -------------------------------------------------------------------------------------------------- structure walk

QString shorten(QString s, int length)
{
	if (length <= 0)
		return {};
	if (s.size() > length)
	{
		const int si = 2 * (length / 3);
		s = s.left(si) + QChar(0x2026) + s.mid(s.size() + 1 - length + si);
	}
	return s;
}

class Walker
{
public:
	Walker(std::vector<Comment> raw, const ParserSettings& settings) : _settings(settings)
	{
		// comments on neighbour lines make one
		for (Comment& c : raw)
		{
			if (!comments.empty() && comments.back().endLine == c.startLine - 1)
			{
				comments.back().text += '\n' + c.text;
				comments.back().endLine = c.endLine;
			}
			else
				comments.push_back(std::move(c));
		}
	}

	std::vector<Comment> comments;

	void statements(const std::vector<NodePtr>& list, CodeNode& parent, size_t from = 0)
	{
		for (size_t i = from; i < list.size(); ++i)
			statement(list[i].get(), parent);
	}

private:
	const ParserSettings& _settings;

	// the names seen on the way to a function or an object, the last one first
	struct Context
	{
		explicit Context(CodeNode& n) : nodes(n) {}
		CodeNode& nodes;
		QStringList names;

		QString name() const
		{
			if (names.isEmpty())
				return QStringLiteral("?");
			QString s;
			for (qsizetype i = names.size() - 1; i > 0; --i)
				s += names[i] + (names[i - 1] == QLatin1String("?") ? '>' : '.');
			return s + names[0];
		}
	};

	QString comment(int startLine)
	{
		QStringList found;
		for (Comment& c : comments)
			if (!c.processed && (c.endLine == startLine || c.endLine == startLine - 1 || c.startLine == startLine + 1))
			{
				found += c.text;
				c.processed = true;
			}
		return found.join('\n').trimmed();
	}

	CodeNode& add(Context& context, const Node& n, const QString& alias, NodeType type)
	{
		CodeNode c;
		c.alias = alias;
		c.type = type;
		c.startLine = n.start.line;
		c.startColumn = n.start.column;
		c.endLine = n.end.line;
		c.endColumn = n.end.column;
		c.comment = comment(n.start.line);
		context.nodes.children.push_back(std::move(c));
		return context.nodes.children.back(); // valid while its own children are added
	}

	void statement(const Node* s, CodeNode& parent)
	{
		if (!s)
			return;
		Context context(parent);
		switch (s->kind)
		{
			case Kind::FunctionDeclaration:
				function(*s, context);
				break;
			case Kind::ClassDeclaration:
				expression(s, context);
				break;
			case Kind::VariableDeclaration:
				for (size_t i = 0; i + 1 < s->list.size(); i += 2)
					if (s->list[i + 1])
					{
						Context child(parent);
						expression(s->list[i].get(), child);
						expression(s->list[i + 1].get(), child);
					}
				break;
			case Kind::ExpressionStatement: case Kind::Return:
				if (!s->list.empty())
					expression(s->list[0].get(), context);
				break;
			case Kind::Block: case Kind::Try:
				statements(s->list, parent);
				break;
			case Kind::If: case Kind::Switch:
				expression(s->list[0].get(), context);
				statements(s->list, parent, 1);
				break;
			default: // loops and the others: as upstream, not looked into
				break;
		}
	}

	void function(const Node& f, Context& context)
	{
		const QString name = f.name.isEmpty() ? context.name() : f.name;
		const bool anonymous = f.name.isEmpty() && name.endsWith('?');
		CodeNode& n = add(context, f, name + '(' + shorten(f.params.join(','), _settings.maxParametersLength) + ')',
			anonymous ? NodeType::AnonymousFunction : NodeType::Function);
		for (const NodePtr& child : f.list)
		{
			if (child && child->kind >= Kind::Function) // the value of an arrow function
			{
				Context c(n);
				expression(child.get(), c);
			}
			else
				statement(child.get(), n);
		}
	}

	void expression(const Node* e, Context& context)
	{
		if (!e)
			return;
		switch (e->kind)
		{
			case Kind::Binary: case Kind::Assignment:
				expression(e->list[0].get(), context);
				expression(e->list[1].get(), context);
				break;
			case Kind::Logical:
				for (const NodePtr& side : e->list)
				{
					Context c(context.nodes);
					c.names = context.names;
					expression(side.get(), c);
				}
				break;
			case Kind::Call:
				expression(e->list[0].get(), context);
				for (size_t i = 1; i < e->list.size(); ++i)
				{
					Context c(context.nodes);
					c.names = context.names;
					c.names.prepend(QStringLiteral("?"));
					expression(e->list[i].get(), c);
				}
				break;
			case Kind::Unary:
				if (!e->list.empty())
					expression(e->list[0].get(), context);
				break;
			case Kind::Function: case Kind::FunctionDeclaration:
				function(*e, context);
				break;
			case Kind::Object: case Kind::Class: case Kind::ClassDeclaration:
			{
				if (e->kind == Kind::Object && e->list.empty())
					break;
				CodeNode& n = add(context, *e, e->name.isEmpty() ? context.name() : e->name, NodeType::Object);
				for (size_t i = 0; i + 1 < e->list.size(); i += 2)
				{
					Context c(n);
					expression(e->list[i].get(), c);
					expression(e->list[i + 1].get(), c);
				}
				break;
			}
			case Kind::Identifier: case Kind::Literal:
				context.names.push_back(e->name);
				break;
			case Kind::Member:
			{
				expression(e->list[1].get(), context);
				Context c(context.nodes);
				expression(e->list[0].get(), c);
				break;
			}
			case Kind::Array:
				for (const NodePtr& element : e->list)
				{
					Context c(context.nodes);
					expression(element.get(), c);
				}
				break;
			case Kind::New:
				for (size_t i = 1; i < e->list.size(); ++i)
				{
					Context c(context.nodes);
					expression(e->list[i].get(), c);
				}
				break;
			default:
				break;
		}
	}
};

// -------------------------------------------------------------------------------------------------- code clean up

// only the line ends, to keep the line numbers
QString spacedChunk(QStringView s)
{
	QString r;
	for (const QChar c : s)
		if (c == '\r' || c == '\n')
			r += c;
	return r;
}

template <typename F> QString replaceMatches(const QString& s, const char* pattern, F replacement)
{
	const QRegularExpression re(QString::fromLatin1(pattern), QRegularExpression::DotMatchesEverythingOption);
	QString out;
	qsizetype last = 0;
	for (auto it = re.globalMatch(s); it.hasNext();)
	{
		const QRegularExpressionMatch m = it.next();
		out += QStringView(s).mid(last, m.capturedStart() - last);
		out += replacement(m.capturedView());
		last = m.capturedEnd();
	}
	return out + s.mid(last);
}

QString killAspNetTags(const QString& source)
{
	// <%= ... %> and <%: ... %> are values: their letters and digits stay
	const QString s = replaceMatches(source, "<%=.*?%>|<%:.*?%>", [](QStringView m) {
		QString r;
		for (const QChar c : m)
			if (c.isLetterOrNumber())
				r += c;
		return r;
	});
	return replaceMatches(s, "<%.*?%>", spacedChunk);
}

// the script of a block; empty when it is not JavaScript
QString scriptOf(const QString& blockText)
{
	const qsizetype tagEnd = blockText.indexOf('>');
	if (tagEnd < 0)
		return {};
	const QString tag = blockText.left(tagEnd + 1);
	if (tag.indexOf(QLatin1String("type="), 0, Qt::CaseInsensitive) > 0)
	{
		static const char* const types[] = { "text/javascript", "text/ecmascript", "application/ecmascript", "application/javascript", "module" };
		bool valid = false;
		for (const char* t : types)
			valid = valid || tag.indexOf(QLatin1String(t), 0, Qt::CaseInsensitive) > 0;
		if (!valid)
			return {};
	}
	if (tag.contains(QLatin1String("runat")) && tag.contains(QLatin1String("server")))
		return {};
	const qsizetype closing = blockText.lastIndexOf('<');
	return blockText.mid(tagEnd + 1, closing - tagEnd - 1);
}

bool extractJs(QString& source)
{
	static const QRegularExpression re(QStringLiteral("<script [\\s\\S]*?>[\\s\\S]*?</script>|<script>[\\s\\S]*?</script>"), QRegularExpression::CaseInsensitiveOption);
	QString out;
	qsizetype last = 0;
	bool found = false;
	for (auto it = re.globalMatch(source); it.hasNext();)
	{
		const QRegularExpressionMatch m = it.next();
		found = true;
		out += spacedChunk(QStringView(source).mid(last, m.capturedStart() - last));
		const QString script = scriptOf(m.captured());
		out += script.isEmpty() ? spacedChunk(m.capturedView()) : script;
		last = m.capturedEnd();
	}
	if (found)
		source = out + spacedChunk(QStringView(source).mid(last));
	return found;
}

bool hideAnonymous(CodeNode& n)
{
	std::erase_if(n.children, hideAnonymous);
	return n.children.empty() && n.type == NodeType::AnonymousFunction;
}

std::vector<TaskItem> taskList(const std::vector<Comment>& comments, const QStringList& keywords)
{
	std::vector<TaskItem> tasks;
	for (const Comment& c : comments)
		for (const QString& keyword : keywords)
		{
			const qsizetype at = keyword.isEmpty() ? -1 : c.text.indexOf(keyword, 0, Qt::CaseInsensitive);
			if (at < 0)
				continue;
			const qsizetype lineEnd = c.text.indexOf('\n', at);
			tasks.push_back({ c.text.mid(at, lineEnd < 0 ? -1 : lineEnd - at), c.startLine });
			break;
		}
	return tasks;
}

}

Result parse(QString code, const QString& fileName, const ParserSettings& settings)
{
	const qsizetype dot = fileName.lastIndexOf('.');
	const QString ext = dot > fileName.lastIndexOf('/') ? fileName.mid(dot + 1).toLower() : QString();

	code.replace(QLatin1String("\r\n"), QLatin1String("\n"));
	code = replaceMatches(code, "jsparser:off.*?jsparser:on", spacedChunk);
	code.replace(QLatin1String("\"<script"), QLatin1String("\"<sxript")).replace(QLatin1String("'<script"), QLatin1String("'<sxript"))
		.replace(QLatin1String("script>\""), QLatin1String("sxript>\"")).replace(QLatin1String("script>'"), QLatin1String("sxript>'"));
	if (settings.fixAspNetTags && settings.fixAspNetTagsExtensions.contains(ext))
		code = killAspNetTags(code);
	if (settings.fixRazorSyntax && settings.fixRazorSyntaxExtensions.contains(ext))
		code.remove('@');
	if (settings.scriptStripEnabled && settings.scriptStripExtensions.contains(ext) && !extractJs(code))
		code.clear();

	Result result;
	result.root.alias = QStringLiteral("All");
	try
	{
		Parser parser(code);
		const std::vector<NodePtr> program = parser.program();
		Walker walker(std::move(parser.comments), settings);
		walker.statements(program, result.root);
		result.tasks = taskList(walker.comments, settings.toDoKeywords);
	}
	catch (const ParseError& e)
	{
		result.errors.push_back({ e.message, e.line, e.column });
	}
	if (settings.hideAnonymousFunctions)
		hideAnonymous(result.root);
	return result;
}

// ---------------------------------------------------------------------------------------------------- find, tool tip

QStringList splitFunctionName(const QString& name)
{
	static const QRegularExpression separators(QStringLiteral("[.|^?!$()'\",; \\->< ]"));
	QStringList parts;
	const auto add = [&](const QString& s) { if (!s.trimmed().isEmpty()) parts += s; };
	for (const QString& word : name.split(separators, Qt::SkipEmptyParts))
	{
		qsizetype last = 0;
		for (qsizetype i = 0; i < word.size(); ++i)
			if (word[i].isUpper() || word[i].isDigit())
			{
				add(word.mid(last, i - last));
				last = i;
			}
		add(word.mid(last));
	}
	return parts;
}

int compareEntities(const QStringList& input, const QStringList& test)
{
	int encounters = 0;
	for (const QString& part : input)
	{
		const int before = encounters;
		for (const QString& t : test)
			if (t.startsWith(part, Qt::CaseInsensitive))
				++encounters;
		if (encounters == before)
			return 0;
	}
	return encounters;
}

QString splitWordsByCamelCase(const QString& s)
{
	QString r;
	for (const QChar c : s)
	{
		if (c.isUpper() && !r.endsWith(' '))
			r += ' ';
		r += c;
	}
	return r.trimmed();
}

QString formatComment(const QString& comment)
{
	static const QRegularExpression edges(QStringLiteral("^[*/| ]+|[*/| ]+$"));
	QStringList lines;
	for (QString line : comment.split(QRegularExpression(QStringLiteral("[\r\n]")), Qt::SkipEmptyParts))
		if (!line.remove(edges).isEmpty())
			lines += line;
	const QString text = lines.join('\n');
	if (!text.contains(QLatin1String("</")))
		return text;

	// an XML documentation comment
	QString summary, returns, rest;
	QStringList parameters;
	bool hasSummary = false, hasReturns = false;
	QXmlStreamReader xml(QStringLiteral("<root>") + text + QStringLiteral("</root>"));
	while (!xml.atEnd())
	{
		xml.readNext();
		if (xml.isStartElement())
		{
			const QString name = xml.name().toString();
			if (name == QLatin1String("param"))
			{
				const QString parameter = xml.attributes().value(QLatin1String("name")).toString().trimmed();
				parameters += QStringLiteral("         ") + parameter + QStringLiteral(": ") + xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
			}
			else if (name == QLatin1String("summary") && !hasSummary)
			{
				hasSummary = true;
				summary = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
			}
			else if (name == QLatin1String("returns") && !hasReturns)
			{
				hasReturns = true;
				returns = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
			}
		}
		else if (xml.isCharacters() && !xml.isWhitespace())
			rest += xml.text();
	}
	if (xml.hasError())
		return text;
	QStringList out;
	if (!summary.isEmpty())
		out << summary << QString();
	if (!parameters.isEmpty())
		out << QStringLiteral("Parameters: ") << parameters;
	if (!rest.trimmed().isEmpty())
		out << rest.trimmed();
	if (!returns.isEmpty())
		out << QStringLiteral("Returns: ") + returns;
	return out.join('\n').trimmed();
}

}
