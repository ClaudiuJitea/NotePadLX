// Poor Man's T-SQL Formatter library, rewritten in C++ for NotePadLX.
// Copyright (C) 2011 Tao Klerks. GNU Affero General Public License v3, see LICENSE.
//
// A line-by-line port of PoorMansTSqlFormatterLibShared: Tokenizers/TSqlStandardTokenizer.cs, ParseTree.cs,
// ParseStructure/*, Parsers/TSqlStandardParser.cs, Formatters/TSqlStandardFormatter.cs, TSqlIdentityFormatter.cs,
// TSqlObfuscatingFormatter.cs (only its default, non-random configuration is used), TSqlStandardFormatterOptions.cs
// and StandardKeywordRemapping.cs. Node names, attribute names and the parser's decisions are upstream's.
// NPLX: "SingleOrDefault" with several matches returns the first match (upstream throws); an exception inside the
//       library becomes std::runtime_error.

#include "PmtsfCore.h"

#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

namespace pmtsf
{
namespace
{
[[noreturn]] void fail(const char* message)
{
	throw std::runtime_error(message);
}

// ---------------------------------------------------------------------------------------------------------------
// SqlStructureConstants

namespace E
{
const QString SqlRoot = QStringLiteral("SqlRoot");
const QString SqlStatement = QStringLiteral("SqlStatement");
const QString SqlClause = QStringLiteral("Clause");
const QString SetOperatorClause = QStringLiteral("SetOperatorClause");
const QString InsertClause = QStringLiteral("InsertClause");
const QString BeginEndBlock = QStringLiteral("BeginEndBlock");
const QString TryBlock = QStringLiteral("TryBlock");
const QString CatchBlock = QStringLiteral("CatchBlock");
const QString BatchSeparator = QStringLiteral("BatchSeparator");
const QString CaseStatement = QStringLiteral("CaseStatement");
const QString CaseInput = QStringLiteral("Input");
const QString CaseWhen = QStringLiteral("When");
const QString CaseThen = QStringLiteral("Then");
const QString CaseElse = QStringLiteral("CaseElse");
const QString IfStatement = QStringLiteral("IfStatement");
const QString ElseClause = QStringLiteral("ElseClause");
const QString BooleanExpression = QStringLiteral("BooleanExpression");
const QString WhileLoop = QStringLiteral("WhileLoop");
const QString CursorDeclaration = QStringLiteral("CursorDeclaration");
const QString CursorForBlock = QStringLiteral("CursorForBlock");
const QString CursorForOptions = QStringLiteral("CursorForOptions");
const QString CteWithClause = QStringLiteral("CTEWithClause");
const QString CteAlias = QStringLiteral("CTEAlias");
const QString CteAsBlock = QStringLiteral("CTEAsBlock");
const QString BeginTransaction = QStringLiteral("BeginTransaction");
const QString CommitTransaction = QStringLiteral("CommitTransaction");
const QString RollbackTransaction = QStringLiteral("RollbackTransaction");
const QString SaveTransaction = QStringLiteral("SaveTransaction");
const QString DdlDeclareBlock = QStringLiteral("DDLDeclareBlock");
const QString DdlProceduralBlock = QStringLiteral("DDLProceduralBlock");
const QString DdlOtherBlock = QStringLiteral("DDLOtherBlock");
const QString DdlAsBlock = QStringLiteral("DDLAsBlock");
const QString DdlParens = QStringLiteral("DDLParens");
const QString DdlSubClause = QStringLiteral("DDLSubClause");
const QString DdlReturns = QStringLiteral("DDLReturns");
const QString DdlDetailParens = QStringLiteral("DDLDetailParens");
const QString DdlWithClause = QStringLiteral("DDLWith");
const QString PermissionsBlock = QStringLiteral("PermissionsBlock");
const QString PermissionsDetail = QStringLiteral("PermissionsDetail");
const QString PermissionsTarget = QStringLiteral("PermissionsTarget");
const QString PermissionsRecipient = QStringLiteral("PermissionsRecipient");
const QString TriggerCondition = QStringLiteral("TriggerCondition");
const QString SelectionTargetParens = QStringLiteral("SelectionTargetParens");
const QString ExpressionParens = QStringLiteral("ExpressionParens");
const QString FunctionParens = QStringLiteral("FunctionParens");
const QString InParens = QStringLiteral("InParens");
const QString FunctionKeyword = QStringLiteral("FunctionKeyword");
const QString DataTypeKeyword = QStringLiteral("DataTypeKeyword");
const QString CompoundKeyword = QStringLiteral("CompoundKeyword");
const QString OtherKeyword = QStringLiteral("OtherKeyword");
const QString Label = QStringLiteral("Label");
const QString ContainerOpen = QStringLiteral("ContainerOpen");
const QString ContainerMultiStatement = QStringLiteral("ContainerMultiStatementBody");
const QString ContainerSingleStatement = QStringLiteral("ContainerSingleStatementBody");
const QString ContainerGeneralContent = QStringLiteral("ContainerContentBody");
const QString ContainerClose = QStringLiteral("ContainerClose");
const QString SelectionTarget = QStringLiteral("SelectionTarget");
const QString MergeClause = QStringLiteral("MergeClause");
const QString MergeTarget = QStringLiteral("MergeTarget");
const QString MergeUsing = QStringLiteral("MergeUsing");
const QString MergeCondition = QStringLiteral("MergeCondition");
const QString MergeWhen = QStringLiteral("MergeWhen");
const QString MergeThen = QStringLiteral("MergeThen");
const QString MergeAction = QStringLiteral("MergeAction");
const QString JoinOnSection = QStringLiteral("JoinOn");
const QString PseudoName = QStringLiteral("PseudoName");
const QString WhiteSpace = QStringLiteral("WhiteSpace");
const QString OtherNode = QStringLiteral("Other");
const QString CommentSingleLine = QStringLiteral("SingleLineComment");
const QString CommentSingleLineCStyle = QStringLiteral("SingleLineCommentCStyle");
const QString CommentMultiLine = QStringLiteral("MultiLineComment");
const QString String = QStringLiteral("String");
const QString NString = QStringLiteral("NationalString");
const QString QuotedString = QStringLiteral("QuotedString");
const QString BracketQuotedName = QStringLiteral("BracketQuotedName");
const QString Comma = QStringLiteral("Comma");
const QString Period = QStringLiteral("Period");
const QString Semicolon = QStringLiteral("Semicolon");
const QString ScopeResolutionOperator = QStringLiteral("ScopeResolutionOperator");
const QString Asterisk = QStringLiteral("Asterisk");
const QString EqualsSign = QStringLiteral("EqualsSign");
const QString AlphaOperator = QStringLiteral("AlphaOperator");
const QString OtherOperator = QStringLiteral("OtherOperator");
const QString AndOperator = QStringLiteral("And");
const QString OrOperator = QStringLiteral("Or");
const QString BetweenCondition = QStringLiteral("Between");
const QString BetweenLowerBound = QStringLiteral("LowerBound");
const QString BetweenUpperBound = QStringLiteral("UpperBound");
const QString NumberValue = QStringLiteral("NumberValue");
const QString MonetaryValue = QStringLiteral("MonetaryValue");
const QString BinaryValue = QStringLiteral("BinaryValue");
} // namespace E

const QString A_ErrorFound = QStringLiteral("errorFound");
const QString A_HasError = QStringLiteral("hasError");
const QString A_SimpleText = QStringLiteral("simpleText");

bool isComment(const QString& name)
{
	return name == E::CommentMultiLine || name == E::CommentSingleLine || name == E::CommentSingleLineCStyle;
}

bool isNonContent(const QString& name)
{
	return name == E::WhiteSpace || isComment(name);
}

bool isNonSemanticContent(const QString& name)
{
	return name == E::SqlClause || name == E::DdlProceduralBlock || name == E::DdlOtherBlock || name == E::DdlDeclareBlock;
}

bool hasLineBreak(const QString& s)
{
	return s.contains(QLatin1Char('\r')) || s.contains(QLatin1Char('\n'));
}

QString upper(const QString& s)
{
	return s.toUpper();
}

// ---------------------------------------------------------------------------------------------------------------
// tokens (Token, TokenList, SqlTokenType)

enum class TokenType
{
	OpenParens,
	CloseParens,
	WhiteSpace,
	OtherNode,
	SingleLineComment,
	SingleLineCommentCStyle,
	MultiLineComment,
	String,
	NationalString,
	BracketQuotedName,
	QuotedString,
	Comma,
	Period,
	Semicolon,
	Colon,
	Asterisk,
	EqualsSign,
	MonetaryValue,
	Number,
	BinaryValue,
	OtherOperator,
	PseudoName
};

struct Token
{
	TokenType type;
	QString value;
};

struct TokenList
{
	std::vector<Token> tokens;
	bool hasUnfinishedToken = false;
	int size() const { return static_cast<int>(tokens.size()); }
	const Token& operator[](int i) const { return tokens[static_cast<size_t>(i)]; }
};

// ---------------------------------------------------------------------------------------------------------------
// TSqlStandardTokenizer

enum class TT
{
	WhiteSpace,
	OtherNode,
	SingleLineComment,
	SingleLineCommentCStyle,
	BlockComment,
	String,
	NString,
	QuotedString,
	BracketQuotedName,
	OtherOperator,
	Number,
	BinaryValue,
	MonetaryValue,
	DecimalValue,
	FloatValue,
	PseudoName,
	SingleAsterisk,
	SingleDollar,
	SingleHyphen,
	SingleSlash,
	SingleN,
	SingleLT,
	SingleGT,
	SingleExclamation,
	SinglePeriod,
	SingleZero,
	SinglePipe,
	SingleEquals,
	SingleOtherCompoundableOperator
};

bool isWhitespace(char16_t c)
{
	return c == ' ' || c == '\t' || c == 10 || c == 13;
}

bool isOperatorCharacter(char16_t c)
{
	return c == '/' || c == '-' || c == '+' || c == '%' || c == '*' || c == '&' || c == '|' || c == '^' || c == '=' || c == '<' || c == '>' || c == '~';
}

bool isCompoundableOperatorCharacter(char16_t c)
{
	return c == '/' || c == '-' || c == '+' || c == '*' || c == '%' || c == '&' || c == '^' || c == '<' || c == '>' || c == '|';
}

bool isCurrencyPrefix(char16_t c)
{
	switch (c)
	{
	case 0x0024: case 0x00A2: case 0x00A3: case 0x00A4: case 0x00A5: case 0x09F2: case 0x09F3: case 0x0E3F: case 0x17DB:
	case 0x20A0: case 0x20A1: case 0x20A2: case 0x20A3: case 0x20A4: case 0x20A5: case 0x20A6: case 0x20A7: case 0x20A8:
	case 0x20A9: case 0x20AA: case 0x20AB: case 0x20AC: case 0x20AD: case 0x20AE: case 0x20AF: case 0x20B0: case 0x20B1:
	case 0xFDFC: case 0xFE69: case 0xFF04: case 0xFFE0: case 0xFFE1: case 0xFFE5: case 0xFFE6:
		return true;
	default:
		return false;
	}
}

bool isNonWordCharacter(char16_t c)
{
	return isWhitespace(c) || isOperatorCharacter(c) || (isCurrencyPrefix(c) && c != '$') || c == '\'' || c == '"' || c == ',' || c == '.' || c == '['
		|| c == '(' || c == ')' || c == '!' || c == ';' || c == ':';
}

class Tokenizer
{
public:
	explicit Tokenizer(const QString& input) : _input(input) {}

	TokenList run()
	{
		readNext();
		while (_hasCurrent)
		{
			if (!_type)
			{
				processOrOpenToken();
				readNext();
				continue;
			}
			const char16_t c = current();
			switch (*_type)
			{
			case TT::WhiteSpace:
				if (isWhitespace(c))
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::SinglePeriod:
				if (c >= '0' && c <= '9')
				{
					_type = TT::DecimalValue;
					_value += QLatin1Char('.');
					consume();
				}
				else
				{
					_value += QLatin1Char('.');
					completeAndProcessNext();
				}
				break;
			case TT::SingleZero:
				if (c == 'x' || c == 'X')
				{
					_type = TT::BinaryValue;
					_value += QLatin1Char('0');
					consume();
				}
				else if (c >= '0' && c <= '9')
				{
					_type = TT::Number;
					_value += QLatin1Char('0');
					consume();
				}
				else if (c == '.')
				{
					_type = TT::DecimalValue;
					_value += QLatin1Char('0');
					consume();
				}
				else
				{
					_value += QLatin1Char('0');
					completeAndProcessNext();
				}
				break;
			case TT::Number:
				if (c == 'e' || c == 'E')
				{
					_type = TT::FloatValue;
					consume();
				}
				else if (c == '.')
				{
					_type = TT::DecimalValue;
					consume();
				}
				else if (c >= '0' && c <= '9')
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::DecimalValue:
				if (c == 'e' || c == 'E')
				{
					_type = TT::FloatValue;
					consume();
				}
				else if (c >= '0' && c <= '9')
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::FloatValue:
				if (c >= '0' && c <= '9')
					consume();
				else if ((c == '-' || c == '+') && _value.toUpper().endsWith(QLatin1Char('E')))
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::BinaryValue:
				if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::SingleDollar:
				_value += QLatin1Char('$');
				if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
					_type = TT::PseudoName;
				else
					_type = TT::MonetaryValue;
				consume();
				break;
			case TT::MonetaryValue:
				if (c >= '0' && c <= '9')
					consume();
				else if (c == '-' && _value.size() == 1)
					consume();
				else if (c == '.' && !_value.contains(QLatin1Char('.')))
					consume();
				else
					completeAndProcessNext();
				break;
			case TT::SingleHyphen:
				if (c == '-')
				{
					_type = TT::SingleLineComment;
					_hasCurrent = false; // discarding the hyphen
				}
				else if (c == '=')
				{
					_type = TT::OtherOperator;
					_value += QLatin1Char('-');
					appendAndComplete();
				}
				else
				{
					_type = TT::OtherOperator;
					_value += QLatin1Char('-');
					completeAndProcessNext();
				}
				break;
			case TT::SingleSlash:
				if (c == '*')
				{
					_type = TT::BlockComment;
					_hasCurrent = false; // discarding the asterisk
					_commentNesting++;
				}
				else if (c == '/')
				{
					_type = TT::SingleLineCommentCStyle;
					_hasCurrent = false; // discarding the slash
				}
				else if (c == '=')
				{
					_type = TT::OtherOperator;
					_value += QLatin1Char('/');
					appendAndComplete();
				}
				else
				{
					_type = TT::OtherOperator;
					_value += QLatin1Char('/');
					completeAndProcessNext();
				}
				break;
			case TT::SingleLineComment:
			case TT::SingleLineCommentCStyle:
				if (c == 13 || c == 10)
				{
					if (c == 13 && peek() == 10)
					{
						consume();
						readNext();
					}
					appendAndComplete();
				}
				else
					consume();
				break;
			case TT::BlockComment:
				if (c == '*')
				{
					if (peek() == '/')
					{
						_commentNesting--;
						if (_commentNesting > 0)
						{
							consume();
							readNext();
							consume();
						}
						else
						{
							_hasCurrent = false; // discarding the asterisk
							readNext();
							swallowAndComplete();
						}
					}
					else
						consume();
				}
				else if (c == '/' && peek() == '*')
				{
					consume();
					readNext();
					consume();
					_commentNesting++;
				}
				else
					consume();
				break;
			case TT::OtherNode:
			case TT::PseudoName:
				if (isNonWordCharacter(c))
					completeAndProcessNext();
				else
					consume();
				break;
			case TT::SingleN:
				if (c == '\'')
				{
					_type = TT::NString;
					_hasCurrent = false; // discarding the apostrophe
				}
				else if (isNonWordCharacter(c))
					completeAndProcessNext();
				else
				{
					_type = TT::OtherNode;
					_value += QLatin1Char('N');
					consume();
				}
				break;
			case TT::NString:
			case TT::String:
				quoted('\'');
				break;
			case TT::QuotedString:
				quoted('"');
				break;
			case TT::BracketQuotedName:
				quoted(']');
				break;
			case TT::SingleLT:
				_value += QLatin1Char('<');
				_type = TT::OtherOperator;
				if (c == '=' || c == '>' || c == '<')
					appendAndComplete();
				else
					completeAndProcessNext();
				break;
			case TT::SingleGT:
				_value += QLatin1Char('>');
				_type = TT::OtherOperator;
				if (c == '=' || c == '>')
					appendAndComplete();
				else
					completeAndProcessNext();
				break;
			case TT::SingleAsterisk:
				_value += QLatin1Char('*');
				if (c == '=')
				{
					_type = TT::OtherOperator;
					appendAndComplete();
				}
				else
					completeAndProcessNext();
				break;
			case TT::SingleOtherCompoundableOperator:
				_type = TT::OtherOperator;
				if (c == '=')
					appendAndComplete();
				else
					completeAndProcessNext();
				break;
			case TT::SinglePipe:
				_type = TT::OtherOperator;
				_value += QLatin1Char('|');
				if (c == '=' || c == '|')
					appendAndComplete();
				else
					completeAndProcessNext();
				break;
			case TT::SingleEquals:
				_value += QLatin1Char('=');
				if (c == '=')
					appendAndComplete();
				else
					completeAndProcessNext();
				break;
			case TT::OtherOperator:
				fail("In-progress node unrecognized!");
			case TT::SingleExclamation:
				_value += QLatin1Char('!');
				if (c == '=' || c == '<' || c == '>')
				{
					_type = TT::OtherOperator;
					appendAndComplete();
				}
				else
				{
					_type = TT::OtherNode;
					completeAndProcessNext();
				}
				break;
			}
			readNext();
		}
		if (_type)
		{
			if (*_type == TT::BlockComment || *_type == TT::String || *_type == TT::NString || *_type == TT::QuotedString || *_type == TT::BracketQuotedName)
				_out.hasUnfinishedToken = true;
			swallowAndComplete();
		}
		return std::move(_out);
	}

private:
	void quoted(char16_t quote)
	{
		if (current() == quote)
		{
			if (peek() == quote)
			{
				consume(); // the character, once
				readNext();
				_hasCurrent = false; // the doubled one is thrown away
			}
			else
				swallowAndComplete();
		}
		else
			consume();
	}

	char16_t current() const
	{
		if (!_hasCurrent)
			fail("The current character has already been consumed");
		return _currentChar;
	}

	int peek() const { return _pos < _input.size() ? _input.at(_pos).unicode() : -1; }

	void readNext()
	{
		if (_hasCurrent)
			fail("Unprocessed character detected!");
		if (_pos < _input.size())
		{
			_currentChar = _input.at(_pos++).unicode();
			_hasCurrent = true;
		}
	}

	void consume()
	{
		_value += QChar(current());
		_hasCurrent = false;
	}

	void completeAndProcessNext()
	{
		complete();
		processOrOpenToken();
	}

	void appendAndComplete()
	{
		consume();
		complete();
	}

	void swallowAndComplete()
	{
		_hasCurrent = false;
		complete();
	}

	void saveCurrentChar(TokenType type)
	{
		const char16_t c = current();
		_hasCurrent = false;
		save(type, QString(QChar(c)));
	}

	void save(TokenType type, const QString& value) { _out.tokens.push_back({type, value}); }

	void processOrOpenToken()
	{
		if (_type)
			fail("Cannot start a new Token: existing Tokenization Type is not null");
		_value.clear();
		const char16_t c = current();
		auto swallow = [this](TT t) {
			_type = t;
			_hasCurrent = false;
		};
		if (isWhitespace(c))
		{
			_type = TT::WhiteSpace;
			consume();
		}
		else if (c == '-')
			swallow(TT::SingleHyphen);
		else if (c == '$')
			swallow(TT::SingleDollar);
		else if (c == '/')
			swallow(TT::SingleSlash);
		else if (c == 'N')
			swallow(TT::SingleN);
		else if (c == '\'')
			swallow(TT::String);
		else if (c == '"')
			swallow(TT::QuotedString);
		else if (c == '[')
			swallow(TT::BracketQuotedName);
		else if (c == '(')
			saveCurrentChar(TokenType::OpenParens);
		else if (c == ')')
			saveCurrentChar(TokenType::CloseParens);
		else if (c == ',')
			saveCurrentChar(TokenType::Comma);
		else if (c == '.')
			swallow(TT::SinglePeriod);
		else if (c == '0')
			swallow(TT::SingleZero);
		else if (c >= '1' && c <= '9')
		{
			_type = TT::Number;
			consume();
		}
		else if (isCurrencyPrefix(c))
		{
			_type = TT::MonetaryValue;
			consume();
		}
		else if (c == ';')
			saveCurrentChar(TokenType::Semicolon);
		else if (c == ':')
			saveCurrentChar(TokenType::Colon);
		else if (c == '*')
			swallow(TT::SingleAsterisk);
		else if (c == '=')
			swallow(TT::SingleEquals);
		else if (c == '<')
			swallow(TT::SingleLT);
		else if (c == '>')
			swallow(TT::SingleGT);
		else if (c == '!')
			swallow(TT::SingleExclamation);
		else if (c == '|')
			swallow(TT::SinglePipe);
		else if (isCompoundableOperatorCharacter(c))
		{
			_type = TT::SingleOtherCompoundableOperator;
			consume();
		}
		else if (isOperatorCharacter(c))
			saveCurrentChar(TokenType::OtherOperator);
		else
		{
			_type = TT::OtherNode;
			consume();
		}
	}

	void complete()
	{
		if (!_type)
			fail("Cannot complete Token, as there is no current Tokenization Type");
		switch (*_type)
		{
		case TT::BlockComment:
			save(TokenType::MultiLineComment, _value);
			break;
		case TT::OtherNode:
			save(TokenType::OtherNode, _value);
			break;
		case TT::PseudoName:
			save(TokenType::PseudoName, _value);
			break;
		case TT::SingleLineComment:
			save(TokenType::SingleLineComment, _value);
			break;
		case TT::SingleLineCommentCStyle:
			save(TokenType::SingleLineCommentCStyle, _value);
			break;
		case TT::SingleHyphen:
			save(TokenType::OtherOperator, QStringLiteral("-"));
			break;
		case TT::SingleDollar:
			save(TokenType::MonetaryValue, QStringLiteral("$"));
			break;
		case TT::SingleSlash:
			save(TokenType::OtherOperator, QStringLiteral("/"));
			break;
		case TT::WhiteSpace:
			save(TokenType::WhiteSpace, _value);
			break;
		case TT::SingleN:
			save(TokenType::OtherNode, QStringLiteral("N"));
			break;
		case TT::SingleExclamation:
			save(TokenType::OtherNode, QStringLiteral("!"));
			break;
		case TT::SinglePipe:
			save(TokenType::OtherNode, QStringLiteral("|"));
			break;
		case TT::SingleGT:
			save(TokenType::OtherOperator, QStringLiteral(">"));
			break;
		case TT::SingleLT:
			save(TokenType::OtherOperator, QStringLiteral("<"));
			break;
		case TT::NString:
			save(TokenType::NationalString, _value);
			break;
		case TT::String:
			save(TokenType::String, _value);
			break;
		case TT::QuotedString:
			save(TokenType::QuotedString, _value);
			break;
		case TT::BracketQuotedName:
			save(TokenType::BracketQuotedName, _value);
			break;
		case TT::OtherOperator:
		case TT::SingleOtherCompoundableOperator:
			save(TokenType::OtherOperator, _value);
			break;
		case TT::SingleZero:
			save(TokenType::Number, QStringLiteral("0"));
			break;
		case TT::SinglePeriod:
			save(TokenType::Period, QStringLiteral("."));
			break;
		case TT::SingleAsterisk:
			save(TokenType::Asterisk, _value);
			break;
		case TT::SingleEquals:
			save(TokenType::EqualsSign, _value);
			break;
		case TT::Number:
		case TT::DecimalValue:
		case TT::FloatValue:
			save(TokenType::Number, _value);
			break;
		case TT::BinaryValue:
			save(TokenType::BinaryValue, _value);
			break;
		case TT::MonetaryValue:
			save(TokenType::MonetaryValue, _value);
			break;
		}
		_type.reset();
	}

	const QString& _input;
	qsizetype _pos = 0;
	char16_t _currentChar = 0;
	bool _hasCurrent = false;
	std::optional<TT> _type;
	QString _value;
	int _commentNesting = 0;
	TokenList _out;
};

// ---------------------------------------------------------------------------------------------------------------
// ParseStructure: Node, NodeImpl, NodeFactory, NodeExtensions

struct Node
{
	QString name;
	QString text;
	QMap<QString, QString> attributes;
	Node* parent = nullptr;
	std::vector<Node*> children;

	QString attr(const QString& key) const { return attributes.value(key); } // null when missing
	void setAttr(const QString& key, const QString& value) { attributes[key] = value; }

	void addChild(Node* child)
	{
		if (child->parent)
			fail("Child cannot already have a parent!");
		child->parent = this;
		children.push_back(child);
	}
	void insertChildBefore(Node* child, Node* existing)
	{
		if (child->parent)
			fail("Child cannot already have a parent!");
		const auto it = std::find(children.begin(), children.end(), existing);
		if (it == children.end())
			fail("Index was out of range.");
		child->parent = this;
		children.insert(it, child);
	}
	void removeChild(Node* child)
	{
		const auto it = std::find(children.begin(), children.end(), child);
		if (it != children.end())
			children.erase(it);
		child->parent = nullptr;
	}

	Node* followingChild(const Node* from) const
	{
		for (size_t i = 0; i < children.size(); i++)
			if (children[i] == from)
				return i + 1 < children.size() ? children[i + 1] : nullptr;
		return nullptr;
	}
	Node* previousChild(const Node* from) const
	{
		Node* previous = nullptr;
		for (Node* c : children)
		{
			if (c == from)
				return previous;
			previous = c;
		}
		return nullptr;
	}
	Node* nextSibling() const { return parent ? parent->followingChild(this) : nullptr; }
	Node* previousSibling() const { return parent ? parent->previousChild(this) : nullptr; }
	Node* root()
	{
		Node* n = this;
		while (n->parent)
			n = n->parent;
		return n;
	}
	std::vector<Node*> childrenByName(const QString& n) const
	{
		std::vector<Node*> out;
		for (Node* c : children)
			if (c->name == n)
				out.push_back(c);
		return out;
	}
	std::vector<Node*> commentChildren() const
	{
		std::vector<Node*> out;
		for (Node* c : children)
			if (isComment(c->name))
				out.push_back(c);
		return out;
	}
	std::vector<Node*> contentChildren() const // ChildrenExcludingNames(ENAMELIST_NONCONTENT)
	{
		std::vector<Node*> out;
		for (Node* c : children)
			if (!isNonContent(c->name))
				out.push_back(c);
		return out;
	}
	Node* firstContentChild() const
	{
		for (Node* c : children)
			if (!isNonContent(c->name))
				return c;
		return nullptr;
	}
	Node* lastContentChild() const
	{
		for (auto it = children.rbegin(); it != children.rend(); ++it)
			if (!isNonContent((*it)->name))
				return *it;
		return nullptr;
	}
	Node* childByName(const QString& n) const
	{
		for (Node* c : children)
			if (c->name == n)
				return c;
		return nullptr;
	}
};

class Document
{
public:
	Node* create(const QString& name, const QString& text)
	{
		_nodes.emplace_back();
		Node* n = &_nodes.back();
		n->name = name;
		n->text = text;
		return n;
	}

private:
	std::deque<Node> _nodes;
};

Node* extractStructureBetween(Document& doc, Node* startingElement, Node* endingElement)
{
	Node* currentNode = startingElement;
	Node* previousNode = nullptr;
	Node* remainder = nullptr;
	Node* remainderPosition = nullptr;
	while (currentNode)
	{
		if (currentNode == endingElement)
			break;
		if (previousNode)
		{
			Node* copy = doc.create(currentNode->name, currentNode->text);
			copy->attributes = currentNode->attributes;
			if (!remainderPosition)
			{
				remainderPosition = copy;
				remainder = copy;
			}
			else if (currentNode == previousNode->parent && remainderPosition->parent)
				remainderPosition = remainderPosition->parent;
			else if (currentNode == previousNode->parent && !remainderPosition->parent)
			{
				copy->addChild(remainderPosition);
				remainderPosition = copy;
				remainder = copy;
			}
			else if (currentNode == previousNode->nextSibling() && remainderPosition->parent)
			{
				remainderPosition->parent->addChild(copy);
				remainderPosition = copy;
			}
			else if (currentNode == previousNode->nextSibling() && !remainderPosition->parent)
			{
				if (!currentNode->parent)
					fail("Object reference not set to an instance of an object.");
				Node* copyOfParent = doc.create(currentNode->parent->name, currentNode->parent->text);
				remainder = copyOfParent;
				remainder->addChild(remainderPosition);
				remainder->addChild(copy);
				remainderPosition = copy;
			}
			else
			{
				remainderPosition->addChild(copy);
				remainderPosition = copy;
			}
		}
		Node* nextNode = nullptr;
		if (previousNode && !currentNode->children.empty() && currentNode != previousNode->parent)
			nextNode = currentNode->children.front();
		else if (currentNode->nextSibling())
			nextNode = currentNode->nextSibling();
		else
			nextNode = currentNode->parent;
		previousNode = currentNode;
		currentNode = nextNode;
	}
	return remainder;
}

// ---------------------------------------------------------------------------------------------------------------
// ParseTree

class ParseTree
{
public:
	explicit ParseTree(Document& doc) : _doc(doc)
	{
		_root = doc.create(E::SqlRoot, QString());
		_current = _root;
	}

	Node* root() const { return _root; }
	Node* current() const { return _current; }
	void setCurrent(Node* value)
	{
		if (!value)
			fail("CurrentContainer");
		if (value->root() != _root)
			fail("Current Container node can only be set to an element in the current document.");
		_current = value;
	}
	bool newStatementDue = false;

	void setError()
	{
		_current->setAttr(A_HasError, QStringLiteral("1"));
		_root->setAttr(A_ErrorFound, QStringLiteral("1"));
	}

	Node* saveNewElement(const QString& name, const QString& value) { return saveNewElement(name, value, _current); }
	Node* saveNewElement(const QString& name, const QString& value, Node* target)
	{
		Node* n = _doc.create(name, value);
		target->addChild(n);
		return n;
	}
	Node* saveNewElementWithError(const QString& name, const QString& value)
	{
		Node* n = saveNewElement(name, value);
		setError();
		return n;
	}
	Node* saveNewElementAsPriorSibling(const QString& name, const QString& value, Node* before)
	{
		Node* n = _doc.create(name, value);
		before->parent->insertChildBefore(n, before);
		return n;
	}

	void startNewContainer(const QString& name, const QString& openValue, const QString& containerType)
	{
		setCurrent(saveNewElement(name, QString()));
		Node* open = saveNewElement(E::ContainerOpen, QString());
		saveNewElement(E::OtherKeyword, openValue, open);
		setCurrent(saveNewElement(containerType, QString()));
	}

	void startNewStatement() { startNewStatement(_current); }
	void startNewStatement(Node* target)
	{
		newStatementDue = false;
		Node* statement = saveNewElement(E::SqlStatement, QString(), target);
		setCurrent(saveNewElement(E::SqlClause, QString(), statement));
	}

	void escapeAnyBetweenConditions()
	{
		if (pathNameMatches(0, E::BetweenUpperBound) && pathNameMatches(1, E::BetweenCondition))
			moveToAncestorContainer(2);
	}

	void escapeMergeAction()
	{
		if (pathNameMatches(0, E::SqlClause) && pathNameMatches(1, E::SqlStatement) && pathNameMatches(2, E::MergeAction) && hasNonWhiteSpaceNonCommentContent(_current))
			moveToAncestorContainer(4);
	}

	void escapePartialStatementContainers()
	{
		if (pathNameMatches(0, E::DdlProceduralBlock) || pathNameMatches(0, E::DdlOtherBlock) || pathNameMatches(0, E::DdlDeclareBlock))
			moveToAncestorContainer(1);
		else if (pathNameMatches(0, E::ContainerGeneralContent) && pathNameMatches(1, E::CursorForOptions))
			moveToAncestorContainer(3);
		else if (pathNameMatches(0, E::ContainerGeneralContent) && pathNameMatches(1, E::PermissionsRecipient))
			moveToAncestorContainer(3);
		else if (pathNameMatches(0, E::ContainerGeneralContent) && pathNameMatches(1, E::DdlWithClause)
			&& (pathNameMatches(2, E::PermissionsBlock) || pathNameMatches(2, E::DdlProceduralBlock) || pathNameMatches(2, E::DdlOtherBlock)
				|| pathNameMatches(2, E::DdlDeclareBlock)))
			moveToAncestorContainer(3);
		else if (pathNameMatches(0, E::MergeWhen))
			moveToAncestorContainer(2);
		else if (pathNameMatches(0, E::ContainerGeneralContent) && (pathNameMatches(1, E::CteWithClause) || pathNameMatches(1, E::DdlDeclareBlock)))
			moveToAncestorContainer(2);
	}

	void escapeAnySingleOrPartialStatementContainers()
	{
		escapeAnyBetweenConditions();
		escapeAnySelectionTarget();
		escapeJoinCondition();
		if (hasNonWhiteSpaceNonCommentContent(_current))
		{
			escapeCursorForBlock();
			escapeMergeAction();
			escapePartialStatementContainers();
			while (pathNameMatches(0, E::SqlClause) && pathNameMatches(1, E::SqlStatement) && pathNameMatches(2, E::ContainerSingleStatement))
			{
				Node* single = _current->parent->parent;
				if (pathNameMatches(single, 1, E::ElseClause))
					setCurrent(single->parent->parent->parent);
				else
					setCurrent(single->parent->parent);
			}
		}
	}

	void considerStartingNewStatement()
	{
		escapeAnyBetweenConditions();
		escapeAnySelectionTarget();
		escapeJoinCondition();
		Node* previousContainer = _current;
		Node* next = escapeAndLocateNextStatementContainer(false);
		if (next)
		{
			Node* inBetween = _current;
			startNewStatement(next);
			if (inBetween != previousContainer)
				migrateApplicableCommentsFromContainer(inBetween);
			migrateApplicableCommentsFromContainer(previousContainer);
		}
	}

	void considerStartingNewClause()
	{
		escapeAnySelectionTarget();
		escapeAnyBetweenConditions();
		escapePartialStatementContainers();
		escapeJoinCondition();
		if (_current->name == E::SqlClause && hasNonWhiteSpaceNonSingleCommentContent(_current))
		{
			Node* previous = _current;
			setCurrent(saveNewElement(E::SqlClause, QString(), _current->parent));
			migrateApplicableCommentsFromContainer(previous);
		}
		else if (_current->name == E::ExpressionParens || _current->name == E::InParens || _current->name == E::SelectionTargetParens || _current->name == E::SqlStatement)
			setCurrent(saveNewElement(E::SqlClause, QString()));
	}

	void escapeAnySelectionTarget()
	{
		if (pathNameMatches(0, E::SelectionTarget))
			setCurrent(_current->parent);
	}

	void escapeJoinCondition()
	{
		if (pathNameMatches(0, E::ContainerGeneralContent) && pathNameMatches(1, E::JoinOnSection))
			moveToAncestorContainer(2);
	}

	bool findValidBatchEnd()
	{
		Node* next = escapeAndLocateNextStatementContainer(true);
		return next && (next->name == E::SqlRoot || (next->name == E::ContainerGeneralContent && next->parent->name == E::DdlAsBlock));
	}

	bool pathNameMatches(int levelsUp, const QString& name) const { return pathNameMatches(_current, levelsUp, name); }
	static bool pathNameMatches(Node* node, int levelsUp, const QString& name)
	{
		Node* n = node;
		while (levelsUp > 0 && n)
		{
			n = n->parent;
			levelsUp--;
		}
		return n && n->name == name;
	}

	static bool hasNonWhiteSpaceNonCommentContent(Node* container) { return container->firstContentChild() != nullptr; }

	void moveToAncestorContainer(int levelsUp, const QString& targetName = QString())
	{
		Node* candidate = _current;
		while (levelsUp > 0)
		{
			candidate = candidate ? candidate->parent : nullptr;
			levelsUp--;
		}
		if (!candidate)
			fail("Object reference not set to an instance of an object.");
		if (targetName.isEmpty() || candidate->name == targetName)
			setCurrent(candidate);
		else
			fail("Ancestor node does not match expected name!");
	}

private:
	void escapeCursorForBlock()
	{
		if (pathNameMatches(0, E::SqlClause) && pathNameMatches(1, E::SqlStatement) && pathNameMatches(2, E::ContainerGeneralContent)
			&& pathNameMatches(3, E::CursorForBlock) && hasNonWhiteSpaceNonCommentContent(_current))
			moveToAncestorContainer(5);
	}

	Node* escapeAndLocateNextStatementContainer(bool escapeEmptyContainer)
	{
		escapeAnySingleOrPartialStatementContainers();
		if (pathNameMatches(0, E::BooleanExpression) && (pathNameMatches(1, E::IfStatement) || pathNameMatches(1, E::WhileLoop)))
			return saveNewElement(E::ContainerSingleStatement, QString(), _current->parent);
		if (pathNameMatches(0, E::SqlClause) && pathNameMatches(1, E::SqlStatement) && (escapeEmptyContainer || hasNonWhiteSpaceNonSingleCommentContent(_current)))
			return _current->parent->parent;
		return nullptr;
	}

	void migrateApplicableCommentsFromContainer(Node* previousContainer)
	{
		Node* context = previousContainer;
		if (context->children.empty())
			return;
		Node* candidate = context->children.back();
		Node* insertBefore = _current;
		while (candidate)
		{
			if (candidate->name == E::WhiteSpace)
			{
				candidate = candidate->previousSibling();
				continue;
			}
			if (candidate->previousSibling() && isComment(candidate->name) && isNonContent(candidate->previousSibling()->name))
			{
				if (candidate->previousSibling()->name == E::WhiteSpace && hasLineBreak(candidate->previousSibling()->text))
				{
					while (context->children.back() != candidate)
					{
						Node* moving = context->children.back();
						moving->parent->removeChild(moving);
						_current->parent->insertChildBefore(moving, insertBefore);
						insertBefore = moving;
					}
					candidate->parent->removeChild(candidate);
					_current->parent->insertChildBefore(candidate, insertBefore);
					insertBefore = candidate;
					candidate = context->children.empty() ? nullptr : context->children.back();
				}
				else
					candidate = candidate->previousSibling();
			}
			else if (!candidate->text.isEmpty())
				candidate = nullptr;
			else
			{
				context = candidate;
				candidate = candidate->children.empty() ? nullptr : candidate->children.back();
			}
		}
	}

	static bool hasNonWhiteSpaceNonSingleCommentContent(Node* container)
	{
		for (Node* e : container->children)
			if (e->name != E::WhiteSpace && e->name != E::CommentSingleLine && e->name != E::CommentSingleLineCStyle
				&& (e->name != E::CommentMultiLine || hasLineBreak(e->text)))
				return true;
		return false;
	}

	Document& _doc;
	Node* _root;
	Node* _current;
};

// ---------------------------------------------------------------------------------------------------------------
// TSqlStandardParser

enum class KeywordType
{
	OperatorKeyword,
	FunctionKeyword,
	DataTypeKeyword,
	OtherKeyword
};

const QHash<QString, KeywordType>& keywordList()
{
	static const QHash<QString, KeywordType> list = {
#include "PmtsfKeywords.inc"
	};
	return list;
}

const QRegularExpression& joinDetector()
{
	static const QRegularExpression re(QStringLiteral("^((RIGHT|INNER|LEFT|CROSS|FULL) )?(OUTER )?((HASH|LOOP|MERGE|REMOTE) )?(JOIN|APPLY) "));
	return re;
}

// upstream spells out the Unicode letters (\p{L} as of .NET's tables) in the identifier
const QRegularExpression& cursorDetector()
{
	static const QRegularExpression re(QStringLiteral("^DECLARE [#\\$0-9@-Z_a-z\\p{L}]+ ((INSENSITIVE|SCROLL) ){0,2}CURSOR "));
	return re;
}

const QRegularExpression& triggerConditionDetector()
{
	static const QRegularExpression re(QStringLiteral("^(FOR|AFTER|INSTEAD OF)( (INSERT|UPDATE|DELETE) (, (INSERT|UPDATE|DELETE) )?(, (INSERT|UPDATE|DELETE) )?)"));
	return re;
}

bool isStatementStarter(const Token& t)
{
	static const QStringList words = {QStringLiteral("ALTER"), QStringLiteral("BACKUP"), QStringLiteral("BREAK"), QStringLiteral("CLOSE"),
		QStringLiteral("CHECKPOINT"), QStringLiteral("COMMIT"), QStringLiteral("CONTINUE"), QStringLiteral("CREATE"), QStringLiteral("DBCC"),
		QStringLiteral("DEALLOCATE"), QStringLiteral("DELETE"), QStringLiteral("DECLARE"), QStringLiteral("DENY"), QStringLiteral("DROP"),
		QStringLiteral("EXEC"), QStringLiteral("EXECUTE"), QStringLiteral("FETCH"), QStringLiteral("GOTO"), QStringLiteral("GRANT"), QStringLiteral("IF"),
		QStringLiteral("INSERT"), QStringLiteral("KILL"), QStringLiteral("MERGE"), QStringLiteral("OPEN"), QStringLiteral("PRINT"),
		QStringLiteral("RAISERROR"), QStringLiteral("RECONFIGURE"), QStringLiteral("RESTORE"), QStringLiteral("RETURN"), QStringLiteral("REVERT"),
		QStringLiteral("REVOKE"), QStringLiteral("SELECT"), QStringLiteral("SET"), QStringLiteral("SETUSER"), QStringLiteral("SHUTDOWN"),
		QStringLiteral("TRUNCATE"), QStringLiteral("UPDATE"), QStringLiteral("USE"), QStringLiteral("WAITFOR"), QStringLiteral("WHILE")};
	return t.type == TokenType::OtherNode && words.contains(upper(t.value));
}

bool isClauseStarter(const Token& t)
{
	static const QStringList words = {QStringLiteral("DELETE"), QStringLiteral("EXCEPT"), QStringLiteral("FOR"), QStringLiteral("FROM"),
		QStringLiteral("GROUP"), QStringLiteral("HAVING"), QStringLiteral("INNER"), QStringLiteral("INTERSECT"), QStringLiteral("INTO"),
		QStringLiteral("INSERT"), QStringLiteral("MERGE"), QStringLiteral("ORDER"), QStringLiteral("OUTPUT"), QStringLiteral("PIVOT"),
		QStringLiteral("RETURNS"), QStringLiteral("SELECT"), QStringLiteral("UNION"), QStringLiteral("UNPIVOT"), QStringLiteral("UPDATE"),
		QStringLiteral("USING"), QStringLiteral("VALUES"), QStringLiteral("WHERE"), QStringLiteral("WITH")};
	return t.type == TokenType::OtherNode && words.contains(upper(t.value));
}

QString equivalentNodeName(TokenType t)
{
	switch (t)
	{
	case TokenType::WhiteSpace:
		return E::WhiteSpace;
	case TokenType::SingleLineComment:
		return E::CommentSingleLine;
	case TokenType::SingleLineCommentCStyle:
		return E::CommentSingleLineCStyle;
	case TokenType::MultiLineComment:
		return E::CommentMultiLine;
	case TokenType::BracketQuotedName:
		return E::BracketQuotedName;
	case TokenType::Asterisk:
		return E::Asterisk;
	case TokenType::EqualsSign:
		return E::EqualsSign;
	case TokenType::Comma:
		return E::Comma;
	case TokenType::Period:
		return E::Period;
	case TokenType::NationalString:
		return E::NString;
	case TokenType::String:
		return E::String;
	case TokenType::QuotedString:
		return E::QuotedString;
	case TokenType::OtherOperator:
		return E::OtherOperator;
	case TokenType::Number:
		return E::NumberValue;
	case TokenType::MonetaryValue:
		return E::MonetaryValue;
	case TokenType::BinaryValue:
		return E::BinaryValue;
	case TokenType::PseudoName:
		return E::PseudoName;
	default:
		fail("Mapping not found for provided Token Type");
	}
}

class Parser
{
public:
	Parser(Document& doc, const TokenList& tokens) : _doc(doc), _tokens(tokens) {}

	Node* parse()
	{
		ParseTree tree(_doc);
		ParseTree& t = tree;
		t.startNewStatement();
		const int count = _tokens.size();
		int tokenID = 0;
		while (tokenID < count)
		{
			const Token& token = _tokens[tokenID];
			switch (token.type)
			{
			case TokenType::OpenParens:
				openParens(t);
				break;
			case TokenType::CloseParens:
				t.escapeAnySingleOrPartialStatementContainers();
				if (t.current()->name == E::DdlDetailParens || t.current()->name == E::DdlParens || t.current()->name == E::FunctionParens
					|| t.current()->name == E::InParens || t.current()->name == E::ExpressionParens || t.current()->name == E::SelectionTargetParens)
					t.moveToAncestorContainer(1);
				else if (t.current()->name == E::SqlClause && t.current()->parent->name == E::SelectionTargetParens
					&& t.current()->parent->parent->name == E::ContainerGeneralContent && t.current()->parent->parent->parent->name == E::CteAsBlock)
				{
					t.moveToAncestorContainer(4, E::CteWithClause);
					t.setCurrent(t.saveNewElement(E::ContainerGeneralContent, QString()));
				}
				else if (t.current()->name == E::SqlClause
					&& (t.current()->parent->name == E::ExpressionParens || t.current()->parent->name == E::InParens
						|| t.current()->parent->name == E::SelectionTargetParens))
					t.moveToAncestorContainer(2);
				else
					t.saveNewElementWithError(E::OtherNode, QStringLiteral(")"));
				break;
			case TokenType::OtherNode:
				otherNode(t, token, tokenID);
				break;
			case TokenType::Semicolon:
				t.saveNewElement(E::Semicolon, token.value);
				t.newStatementDue = true;
				break;
			case TokenType::Colon:
				if (count > tokenID + 1 && _tokens[tokenID + 1].type == TokenType::Colon)
				{
					t.saveNewElement(E::ScopeResolutionOperator, token.value + _tokens[tokenID + 1].value);
					tokenID++;
				}
				else if (count > tokenID + 1 && _tokens[tokenID + 1].type == TokenType::OtherNode)
				{
					t.saveNewElement(E::OtherNode, token.value + _tokens[tokenID + 1].value);
					tokenID++;
				}
				else
					t.saveNewElementWithError(E::OtherOperator, token.value);
				break;
			case TokenType::Comma:
			{
				const bool isCteSplitter = t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CteWithClause);
				t.saveNewElement(equivalentNodeName(token.type), token.value);
				if (isCteSplitter)
				{
					t.moveToAncestorContainer(1, E::CteWithClause);
					t.setCurrent(t.saveNewElement(E::CteAlias, QString()));
				}
				break;
			}
			case TokenType::EqualsSign:
				t.saveNewElement(E::EqualsSign, token.value);
				if (t.pathNameMatches(0, E::DdlDeclareBlock))
					t.setCurrent(t.saveNewElement(E::ContainerGeneralContent, QString()));
				break;
			case TokenType::MultiLineComment:
			case TokenType::SingleLineComment:
			case TokenType::SingleLineCommentCStyle:
			case TokenType::WhiteSpace:
				if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && t.current()->children.empty())
					t.saveNewElementAsPriorSibling(equivalentNodeName(token.type), token.value, t.current());
				else
					t.saveNewElement(equivalentNodeName(token.type), token.value);
				break;
			case TokenType::BracketQuotedName:
			case TokenType::Asterisk:
			case TokenType::Period:
			case TokenType::OtherOperator:
			case TokenType::NationalString:
			case TokenType::String:
			case TokenType::QuotedString:
			case TokenType::Number:
			case TokenType::BinaryValue:
			case TokenType::MonetaryValue:
			case TokenType::PseudoName:
				t.saveNewElement(equivalentNodeName(token.type), token.value);
				break;
			}
			tokenID++;
		}
		if (_tokens.hasUnfinishedToken)
			t.setError();
		if (!t.findValidBatchEnd())
			t.setError();
		return t.root();
	}

private:
	void openParens(ParseTree& t)
	{
		Node* first = t.current()->firstContentChild();
		Node* last = t.current()->lastContentChild();
		const bool isInsertOrValuesClause = first
			&& ((first->name == E::OtherKeyword && upper(first->text).startsWith(QLatin1String("INSERT")))
				|| (first->name == E::CompoundKeyword && upper(first->attr(A_SimpleText)).startsWith(QLatin1String("INSERT ")))
				|| (first->name == E::OtherKeyword && upper(first->text).startsWith(QLatin1String("VALUES"))));
		if (t.current()->name == E::CteAlias && t.current()->parent->name == E::CteWithClause)
			t.setCurrent(t.saveNewElement(E::DdlParens, QString()));
		else if (t.current()->name == E::ContainerGeneralContent && t.current()->parent->name == E::CteAsBlock)
			t.setCurrent(t.saveNewElement(E::SelectionTargetParens, QString()));
		else if (!first && t.current()->name == E::SelectionTarget)
			t.setCurrent(t.saveNewElement(E::SelectionTargetParens, QString()));
		else if (first && first->name == E::SetOperatorClause)
		{
			t.considerStartingNewClause();
			t.setCurrent(t.saveNewElement(E::SelectionTargetParens, QString()));
		}
		else if (isLatestTokenADdlDetailValue(t))
			t.setCurrent(t.saveNewElement(E::DdlDetailParens, QString()));
		else if (t.current()->name == E::DdlProceduralBlock || t.current()->name == E::DdlOtherBlock || t.current()->name == E::DdlDeclareBlock
			|| (t.current()->name == E::SqlClause && first && first->name == E::OtherKeyword && upper(first->text).startsWith(QLatin1String("OPTION")))
			|| isInsertOrValuesClause)
			t.setCurrent(t.saveNewElement(E::DdlParens, QString()));
		else if (last && last->name == E::AlphaOperator && upper(last->text) == QLatin1String("IN"))
			t.setCurrent(t.saveNewElement(E::InParens, QString()));
		else if (isLatestTokenAMiscName(t))
			t.setCurrent(t.saveNewElement(E::FunctionParens, QString()));
		else
			t.setCurrent(t.saveNewElement(E::ExpressionParens, QString()));
	}

	void otherNode(ParseTree& t, const Token& token, int& tokenID)
	{
		const std::vector<int> positions = significantTokenPositions(tokenID, 7);
		const QString s = extractTokensString(positions, static_cast<int>(positions.size()));
		auto starts = [&s](const char* prefix) { return s.startsWith(QLatin1String(prefix)); };
		const QString& v = token.value;

		if (t.pathNameMatches(0, E::PermissionsDetail))
		{
			if (starts("ON "))
			{
				t.moveToAncestorContainer(1, E::PermissionsBlock);
				t.startNewContainer(E::PermissionsTarget, v, E::ContainerGeneralContent);
			}
			else if (starts("TO ") || starts("FROM "))
			{
				t.moveToAncestorContainer(1, E::PermissionsBlock);
				t.startNewContainer(E::PermissionsRecipient, v, E::ContainerGeneralContent);
			}
			else
				t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("CREATE PROC") || starts("CREATE FUNC") || starts("CREATE TRIGGER ") || starts("CREATE VIEW ") || starts("ALTER PROC")
			|| starts("ALTER FUNC") || starts("ALTER TRIGGER ") || starts("ALTER VIEW "))
		{
			t.considerStartingNewStatement();
			t.setCurrent(t.saveNewElement(E::DdlProceduralBlock, QString()));
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (cursorDetector().match(s).hasMatch())
		{
			t.considerStartingNewStatement();
			t.setCurrent(t.saveNewElement(E::CursorDeclaration, QString()));
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (t.pathNameMatches(0, E::DdlProceduralBlock) && triggerConditionDetector().match(s).hasMatch())
		{
			const QRegularExpressionMatch m = triggerConditionDetector().match(s);
			t.setCurrent(t.saveNewElement(E::TriggerCondition, QString()));
			Node* typeNode = t.saveNewElement(E::CompoundKeyword, QString());
			const QString typeText = m.captured(1);
			typeNode->setAttr(A_SimpleText, typeText);
			const int typeCount = static_cast<int>(typeText.split(QLatin1Char(' ')).size());
			appendNodesWithMapping(t, positions[0], positions[static_cast<size_t>(typeCount - 1)], E::OtherKeyword, typeNode);
			const int conditionCount = static_cast<int>(m.captured(2).split(QLatin1Char(' ')).size()) - 2;
			appendNodesWithMapping(t, positions[static_cast<size_t>(typeCount - 1)] + 1, positions[static_cast<size_t>(typeCount + conditionCount - 1)], E::OtherKeyword, t.current());
			tokenID = positions[static_cast<size_t>(typeCount + conditionCount - 1)];
			t.moveToAncestorContainer(1, E::DdlProceduralBlock);
		}
		else if (starts("FOR "))
		{
			t.escapeAnyBetweenConditions();
			t.escapeAnySelectionTarget();
			t.escapeJoinCondition();
			if (t.pathNameMatches(0, E::CursorDeclaration))
			{
				t.startNewContainer(E::CursorForBlock, v, E::ContainerGeneralContent);
				t.startNewStatement();
			}
			else if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && t.pathNameMatches(2, E::ContainerGeneralContent)
				&& t.pathNameMatches(3, E::CursorForBlock))
			{
				t.moveToAncestorContainer(4, E::CursorDeclaration);
				t.startNewContainer(E::CursorForOptions, v, E::ContainerGeneralContent);
			}
			else
			{
				t.considerStartingNewClause();
				t.saveNewElement(E::OtherKeyword, v);
			}
		}
		else if (starts("DECLARE "))
		{
			t.considerStartingNewStatement();
			t.setCurrent(t.saveNewElement(E::DdlDeclareBlock, QString()));
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("CREATE ") || starts("ALTER "))
		{
			t.considerStartingNewStatement();
			t.setCurrent(t.saveNewElement(E::DdlOtherBlock, QString()));
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("GRANT ") || starts("DENY ") || starts("REVOKE "))
		{
			if (starts("GRANT ") && t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::DdlWithClause)
				&& t.pathNameMatches(2, E::PermissionsBlock) && !t.current()->firstContentChild())
				t.saveNewElement(E::OtherKeyword, v);
			else
			{
				t.considerStartingNewStatement();
				t.startNewContainer(E::PermissionsBlock, v, E::PermissionsDetail);
			}
		}
		else if (t.current()->name == E::DdlProceduralBlock && starts("RETURNS "))
			t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::DdlReturns, QString()));
		else if (starts("AS "))
		{
			if (t.pathNameMatches(0, E::DdlProceduralBlock))
			{
				bool isDataTypeDefinition = false;
				if (positions.size() > 1)
				{
					const auto it = keywordList().constFind(upper(_tokens[positions[1]].value));
					if (it != keywordList().constEnd() && *it == KeywordType::DataTypeKeyword)
						isDataTypeDefinition = true;
				}
				if (isDataTypeDefinition)
					t.saveNewElement(E::OtherKeyword, v);
				else
				{
					t.startNewContainer(E::DdlAsBlock, v, E::ContainerGeneralContent);
					t.startNewStatement();
				}
			}
			else if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::DdlWithClause) && t.pathNameMatches(2, E::DdlProceduralBlock))
			{
				t.moveToAncestorContainer(2, E::DdlProceduralBlock);
				t.startNewContainer(E::DdlAsBlock, v, E::ContainerGeneralContent);
				t.startNewStatement();
			}
			else if (t.pathNameMatches(0, E::CteAlias) && t.pathNameMatches(1, E::CteWithClause))
			{
				t.moveToAncestorContainer(1, E::CteWithClause);
				t.startNewContainer(E::CteAsBlock, v, E::ContainerGeneralContent);
			}
			else
				t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("BEGIN DISTRIBUTED TRANSACTION ") || starts("BEGIN DISTRIBUTED TRAN "))
		{
			t.considerStartingNewStatement();
			processCompoundKeyword(t, t.saveNewElement(E::BeginTransaction, QString()), tokenID, positions, 3);
		}
		else if (starts("BEGIN TRANSACTION ") || starts("BEGIN TRAN "))
		{
			t.considerStartingNewStatement();
			processCompoundKeyword(t, t.saveNewElement(E::BeginTransaction, QString()), tokenID, positions, 2);
		}
		else if (starts("SAVE TRANSACTION ") || starts("SAVE TRAN "))
		{
			t.considerStartingNewStatement();
			processCompoundKeyword(t, t.saveNewElement(E::SaveTransaction, QString()), tokenID, positions, 2);
		}
		else if (starts("COMMIT TRANSACTION ") || starts("COMMIT TRAN ") || starts("COMMIT WORK "))
		{
			t.considerStartingNewStatement();
			processCompoundKeyword(t, t.saveNewElement(E::CommitTransaction, QString()), tokenID, positions, 2);
		}
		else if (starts("COMMIT "))
		{
			t.considerStartingNewStatement();
			t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::CommitTransaction, v));
		}
		else if (starts("ROLLBACK TRANSACTION ") || starts("ROLLBACK TRAN ") || starts("ROLLBACK WORK "))
		{
			t.considerStartingNewStatement();
			processCompoundKeyword(t, t.saveNewElement(E::RollbackTransaction, QString()), tokenID, positions, 2);
		}
		else if (starts("ROLLBACK "))
		{
			t.considerStartingNewStatement();
			t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::RollbackTransaction, v));
		}
		else if (starts("BEGIN TRY ") || starts("BEGIN CATCH "))
		{
			t.considerStartingNewStatement();
			Node* block = t.saveNewElement(starts("BEGIN TRY ") ? E::TryBlock : E::CatchBlock, QString());
			Node* open = t.saveNewElement(E::ContainerOpen, QString(), block);
			processCompoundKeyword(t, open, tokenID, positions, 2);
			Node* multi = t.saveNewElement(E::ContainerMultiStatement, QString(), block);
			t.startNewStatement(multi);
		}
		else if (starts("BEGIN "))
		{
			t.considerStartingNewStatement();
			t.startNewContainer(E::BeginEndBlock, v, E::ContainerMultiStatement);
			t.startNewStatement();
		}
		else if (starts("MERGE "))
		{
			t.considerStartingNewStatement();
			t.considerStartingNewClause();
			t.startNewContainer(E::MergeClause, v, E::MergeTarget);
		}
		else if (starts("USING "))
		{
			if (t.pathNameMatches(0, E::MergeTarget))
			{
				t.moveToAncestorContainer(1, E::MergeClause);
				t.startNewContainer(E::MergeUsing, v, E::SelectionTarget);
			}
			else
				t.saveNewElementWithError(E::OtherNode, v);
		}
		else if (starts("ON "))
		{
			t.escapeAnySelectionTarget();
			if (t.pathNameMatches(0, E::MergeUsing))
			{
				t.moveToAncestorContainer(1, E::MergeClause);
				t.startNewContainer(E::MergeCondition, v, E::ContainerGeneralContent);
			}
			else if (!t.pathNameMatches(0, E::DdlProceduralBlock) && !t.pathNameMatches(0, E::DdlOtherBlock) && !t.pathNameMatches(1, E::DdlWithClause)
				&& !t.pathNameMatches(0, E::ExpressionParens) && !contentStartsWithKeyword(t.current(), QStringLiteral("SET")))
				t.startNewContainer(E::JoinOnSection, v, E::ContainerGeneralContent);
			else
				t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("CASE "))
			t.startNewContainer(E::CaseStatement, v, E::CaseInput);
		else if (starts("WHEN "))
		{
			t.escapeMergeAction();
			if (t.pathNameMatches(0, E::CaseInput) || (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CaseThen)))
			{
				if (t.pathNameMatches(0, E::CaseInput))
					t.moveToAncestorContainer(1, E::CaseStatement);
				else
					t.moveToAncestorContainer(3, E::CaseStatement);
				t.startNewContainer(E::CaseWhen, v, E::ContainerGeneralContent);
			}
			else if ((t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::MergeCondition)) || t.pathNameMatches(0, E::MergeWhen))
			{
				if (t.pathNameMatches(1, E::MergeCondition))
					t.moveToAncestorContainer(2, E::MergeClause);
				else
					t.moveToAncestorContainer(1, E::MergeClause);
				t.startNewContainer(E::MergeWhen, v, E::ContainerGeneralContent);
			}
			else
				t.saveNewElementWithError(E::OtherNode, v);
		}
		else if (starts("THEN "))
		{
			t.escapeAnyBetweenConditions();
			if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CaseWhen))
			{
				t.moveToAncestorContainer(1, E::CaseWhen);
				t.startNewContainer(E::CaseThen, v, E::ContainerGeneralContent);
			}
			else if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::MergeWhen))
			{
				t.moveToAncestorContainer(1, E::MergeWhen);
				t.startNewContainer(E::MergeThen, v, E::MergeAction);
				t.startNewStatement();
			}
			else
				t.saveNewElementWithError(E::OtherNode, v);
		}
		else if (starts("OUTPUT "))
		{
			bool isSprocArgument = false;
			if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement)
				&& (contentStartsWithKeyword(t.current(), QStringLiteral("EXEC")) || contentStartsWithKeyword(t.current(), QStringLiteral("EXECUTE"))
					|| contentStartsWithKeyword(t.current(), std::nullopt)))
				isSprocArgument = true;
			if (t.pathNameMatches(0, E::DdlProceduralBlock))
				isSprocArgument = true;
			if (!isSprocArgument)
			{
				t.escapeMergeAction();
				t.considerStartingNewClause();
			}
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("OPTION "))
		{
			if (!(t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::DdlWithClause)))
			{
				t.escapeMergeAction();
				t.considerStartingNewClause();
			}
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("END TRY ") || starts("END CATCH "))
		{
			const QString& blockName = starts("END TRY ") ? E::TryBlock : E::CatchBlock;
			t.escapeAnySingleOrPartialStatementContainers();
			if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && t.pathNameMatches(2, E::ContainerMultiStatement)
				&& t.pathNameMatches(3, blockName))
			{
				Node* block = t.current()->parent->parent->parent;
				Node* close = t.saveNewElement(E::ContainerClose, QString(), block);
				processCompoundKeyword(t, close, tokenID, positions, 2);
				t.setCurrent(block->parent);
			}
			else
			{
				processCompoundKeyword(t, t.current(), tokenID, positions, 2);
				t.setError();
			}
		}
		else if (starts("END "))
		{
			if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CaseThen))
			{
				t.moveToAncestorContainer(3, E::CaseStatement);
				t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::ContainerClose, QString()));
				t.moveToAncestorContainer(1);
			}
			else if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CaseElse))
			{
				t.moveToAncestorContainer(2, E::CaseStatement);
				t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::ContainerClose, QString()));
				t.moveToAncestorContainer(1);
			}
			else
			{
				t.escapeAnySingleOrPartialStatementContainers();
				if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && t.pathNameMatches(2, E::ContainerMultiStatement)
					&& t.pathNameMatches(3, E::BeginEndBlock))
				{
					Node* begin = t.current()->parent->parent->parent;
					Node* close = t.saveNewElement(E::ContainerClose, QString(), begin);
					t.saveNewElement(E::OtherKeyword, v, close);
					t.setCurrent(begin->parent);
				}
				else
					t.saveNewElementWithError(E::OtherKeyword, v);
			}
		}
		else if (starts("GO "))
		{
			t.escapeAnySingleOrPartialStatementContainers();
			if ((tokenID == 0 || isLineBreakingWhiteSpaceOrComment(_tokens[tokenID - 1])) && isFollowedByLineBreakingWhiteSpaceOrSingleLineCommentOrEnd(tokenID))
			{
				if (t.findValidBatchEnd())
				{
					Node* root = t.root();
					Node* separator = t.saveNewElement(E::BatchSeparator, QString(), root);
					t.saveNewElement(E::OtherKeyword, v, separator);
					t.startNewStatement(root);
				}
				else
					t.saveNewElementWithError(E::OtherKeyword, v);
			}
			else
				t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("EXECUTE AS "))
		{
			const bool inWithOptions = t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::DdlWithClause)
				&& (isLatestTokenAComma(t) || !ParseTree::hasNonWhiteSpaceNonCommentContent(t.current()));
			if (!inWithOptions)
			{
				t.considerStartingNewStatement();
				t.considerStartingNewClause();
			}
			processCompoundKeyword(t, t.current(), tokenID, positions, 2);
		}
		else if (starts("EXEC ") || starts("EXECUTE "))
		{
			bool dontStart = false;
			if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement)
				&& (contentStartsWithKeyword(t.current(), QStringLiteral("INSERT")) || contentStartsWithKeyword(t.current(), QStringLiteral("INSERT INTO"))))
			{
				const size_t clauses = t.current()->parent ? t.current()->parent->childrenByName(E::SqlClause).size() : 0;
				if (clauses == 1)
					dontStart = true;
			}
			if (!dontStart)
				t.considerStartingNewStatement();
			t.considerStartingNewClause();
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (const QRegularExpressionMatch join = joinDetector().match(s); join.hasMatch())
		{
			t.considerStartingNewClause();
			const int keywordCount = static_cast<int>(join.captured(0).split(QLatin1Char(' '), Qt::SkipEmptyParts).size());
			processCompoundKeyword(t, t.current(), tokenID, positions, keywordCount);
			t.setCurrent(t.saveNewElement(E::SelectionTarget, QString()));
		}
		else if (starts("UNION ALL "))
		{
			t.considerStartingNewClause();
			processCompoundKeyword(t, t.saveNewElement(E::SetOperatorClause, QString()), tokenID, positions, 2);
		}
		else if (starts("UNION ") || starts("INTERSECT ") || starts("EXCEPT "))
		{
			t.considerStartingNewClause();
			Node* unionClause = t.saveNewElement(E::SetOperatorClause, QString());
			t.saveNewElement(E::OtherKeyword, v, unionClause);
		}
		else if (starts("WHILE "))
		{
			t.considerStartingNewStatement();
			Node* loop = t.saveNewElement(E::WhileLoop, QString());
			Node* open = t.saveNewElement(E::ContainerOpen, QString(), loop);
			t.saveNewElement(E::OtherKeyword, v, open);
			t.setCurrent(t.saveNewElement(E::BooleanExpression, QString(), loop));
		}
		else if (starts("IF "))
		{
			t.considerStartingNewStatement();
			t.startNewContainer(E::IfStatement, v, E::BooleanExpression);
		}
		else if (starts("ELSE "))
		{
			t.escapeAnyBetweenConditions();
			t.escapeAnySelectionTarget();
			t.escapeJoinCondition();
			if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CaseThen))
			{
				t.moveToAncestorContainer(3, E::CaseStatement);
				t.startNewContainer(E::CaseElse, v, E::ContainerGeneralContent);
			}
			else
			{
				t.escapePartialStatementContainers();
				if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && t.pathNameMatches(2, E::ContainerSingleStatement))
				{
					Node* currentNode = t.current()->parent->parent;
					bool stop = false;
					while (!stop)
					{
						if (ParseTree::pathNameMatches(currentNode, 1, E::IfStatement))
						{
							t.setCurrent(currentNode->parent);
							t.startNewContainer(E::ElseClause, v, E::ContainerSingleStatement);
							t.startNewStatement();
							stop = true;
						}
						else if (ParseTree::pathNameMatches(currentNode, 1, E::ElseClause))
							currentNode = ancestor(currentNode, 5);
						else if (ParseTree::pathNameMatches(currentNode, 1, E::WhileLoop))
							currentNode = ancestor(currentNode, 4);
						else
						{
							t.saveNewElementWithError(E::OtherKeyword, v);
							stop = true;
						}
					}
				}
				else
					t.saveNewElementWithError(E::OtherKeyword, v);
			}
		}
		else if (starts("INSERT INTO "))
		{
			t.considerStartingNewStatement();
			t.considerStartingNewClause();
			processCompoundKeyword(t, t.current(), tokenID, positions, 2);
		}
		else if (starts("NATIONAL CHARACTER VARYING ") || starts("NATIONAL CHAR VARYING "))
			processCompoundKeyword(t, t.current(), tokenID, positions, 3);
		else if (starts("BINARY VARYING ") || starts("CHAR VARYING ") || starts("CHARACTER VARYING ") || starts("DOUBLE PRECISION ")
			|| starts("NATIONAL CHARACTER ") || starts("NATIONAL CHAR ") || starts("NATIONAL TEXT "))
			processCompoundKeyword(t, t.current(), tokenID, positions, 2);
		else if (starts("INSERT "))
		{
			t.considerStartingNewStatement();
			t.considerStartingNewClause();
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("BULK INSERT "))
		{
			t.considerStartingNewStatement();
			t.considerStartingNewClause();
			processCompoundKeyword(t, t.current(), tokenID, positions, 2);
		}
		else if (starts("SELECT "))
		{
			if (t.newStatementDue)
				t.considerStartingNewStatement();
			bool dontStart = false;
			if (t.pathNameMatches(0, E::SqlClause))
			{
				const std::vector<Node*> clauses = t.current()->parent->childrenByName(E::SqlClause);
				bool precededByInsert = false;
				for (Node* c : clauses)
					if (contentStartsWithKeyword(c, QStringLiteral("INSERT")))
						precededByInsert = true;
				if (precededByInsert)
				{
					bool select = false, values = false, exec = false;
					for (Node* c : clauses)
					{
						if (contentStartsWithKeyword(c, QStringLiteral("SELECT")))
							select = true;
						if (contentStartsWithKeyword(c, QStringLiteral("VALUES")))
							values = true;
						if (contentStartsWithKeyword(c, QStringLiteral("EXEC")) || contentStartsWithKeyword(c, QStringLiteral("EXECUTE")))
							exec = true;
					}
					if (!select && !values && !exec)
						dontStart = true;
				}
				Node* firstEntry = t.current()->firstContentChild();
				if (firstEntry && firstEntry->name == E::SetOperatorClause)
					dontStart = true;
			}
			if (!dontStart)
				t.considerStartingNewStatement();
			t.considerStartingNewClause();
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("UPDATE "))
		{
			if (t.newStatementDue)
				t.considerStartingNewStatement();
			if (!(t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::CursorForOptions)))
			{
				t.considerStartingNewStatement();
				t.considerStartingNewClause();
			}
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("TO "))
		{
			if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::PermissionsTarget))
			{
				t.moveToAncestorContainer(2, E::PermissionsBlock);
				t.startNewContainer(E::PermissionsRecipient, v, E::ContainerGeneralContent);
			}
			else
				t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("FROM "))
		{
			if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::PermissionsTarget))
			{
				t.moveToAncestorContainer(2, E::PermissionsBlock);
				t.startNewContainer(E::PermissionsRecipient, v, E::ContainerGeneralContent);
			}
			else
			{
				t.considerStartingNewClause();
				t.saveNewElement(E::OtherKeyword, v);
				t.setCurrent(t.saveNewElement(E::SelectionTarget, QString()));
			}
		}
		else if (starts("CASCADE ") && t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::PermissionsRecipient))
		{
			t.moveToAncestorContainer(2, E::PermissionsBlock);
			t.setCurrent(t.saveNewElement(E::ContainerGeneralContent, QString(), t.saveNewElement(E::DdlWithClause, QString())));
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("SET "))
		{
			Node* first = t.current()->firstContentChild();
			if (!(first && first->name == E::OtherKeyword && upper(first->text).startsWith(QLatin1String("UPDATE"))))
				t.considerStartingNewStatement();
			t.considerStartingNewClause();
			t.saveNewElement(E::OtherKeyword, v);
		}
		else if (starts("BETWEEN "))
		{
			t.setCurrent(t.saveNewElement(E::BetweenCondition, QString()));
			t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::ContainerOpen, QString()));
			t.setCurrent(t.saveNewElement(E::BetweenLowerBound, QString()));
		}
		else if (starts("AND "))
		{
			if (t.pathNameMatches(0, E::BetweenLowerBound))
			{
				t.moveToAncestorContainer(1, E::BetweenCondition);
				t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::ContainerClose, QString()));
				t.setCurrent(t.saveNewElement(E::BetweenUpperBound, QString()));
			}
			else
			{
				t.escapeAnyBetweenConditions();
				t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::AndOperator, QString()));
			}
		}
		else if (starts("OR "))
		{
			t.escapeAnyBetweenConditions();
			t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::OrOperator, QString()));
		}
		else if (starts("WITH "))
		{
			if (t.newStatementDue)
				t.considerStartingNewStatement();
			if (t.pathNameMatches(0, E::SqlClause) && t.pathNameMatches(1, E::SqlStatement) && !ParseTree::hasNonWhiteSpaceNonCommentContent(t.current()))
			{
				t.setCurrent(t.saveNewElement(E::CteWithClause, QString()));
				t.saveNewElement(E::OtherKeyword, v, t.saveNewElement(E::ContainerOpen, QString()));
				t.setCurrent(t.saveNewElement(E::CteAlias, QString()));
			}
			else if (t.pathNameMatches(0, E::ContainerGeneralContent) && t.pathNameMatches(1, E::PermissionsRecipient))
			{
				t.moveToAncestorContainer(2, E::PermissionsBlock);
				t.startNewContainer(E::DdlWithClause, v, E::ContainerGeneralContent);
			}
			else if (t.pathNameMatches(0, E::DdlProceduralBlock) || t.pathNameMatches(0, E::DdlOtherBlock))
				t.startNewContainer(E::DdlWithClause, v, E::ContainerGeneralContent);
			else if (t.pathNameMatches(0, E::SelectionTarget))
				t.saveNewElement(E::OtherKeyword, v);
			else
			{
				t.considerStartingNewClause();
				t.saveNewElement(E::OtherKeyword, v);
			}
		}
		else if (_tokens.size() > tokenID + 1 && _tokens[tokenID + 1].type == TokenType::Colon
			&& !(_tokens.size() > tokenID + 2 && _tokens[tokenID + 2].type == TokenType::Colon))
		{
			t.considerStartingNewStatement();
			t.saveNewElement(E::Label, v + _tokens[tokenID + 1].value);
			tokenID++;
		}
		else
		{
			if (isStatementStarter(token) || t.newStatementDue)
				t.considerStartingNewStatement();
			if (isClauseStarter(token))
				t.considerStartingNewClause();
			QString newNodeName = E::OtherNode;
			const auto it = keywordList().constFind(upper(v));
			if (it != keywordList().constEnd())
			{
				switch (*it)
				{
				case KeywordType::OperatorKeyword:
					newNodeName = E::AlphaOperator;
					break;
				case KeywordType::FunctionKeyword:
					newNodeName = E::FunctionKeyword;
					break;
				case KeywordType::DataTypeKeyword:
					newNodeName = E::DataTypeKeyword;
					break;
				case KeywordType::OtherKeyword:
					t.escapeAnySelectionTarget();
					newNodeName = E::OtherKeyword;
					break;
				}
			}
			t.saveNewElement(newNodeName, v);
		}
	}

	static Node* ancestor(Node* n, int levels)
	{
		while (levels-- > 0)
		{
			if (!n)
				fail("Object reference not set to an instance of an object.");
			n = n->parent;
		}
		return n;
	}

	static bool contentStartsWithKeyword(Node* container, const std::optional<QString>& match)
	{
		Node* first = container->firstContentChild();
		QString keyword;
		if (first && first->name == E::OtherKeyword && !first->text.isNull())
			keyword = upper(first->text);
		if (first && first->name == E::CompoundKeyword)
			keyword = first->attr(A_SimpleText);
		if (!keyword.isNull())
		{
			// C#: null + " " is " "
			const QString m = match.value_or(QString());
			return (match && keyword == m) || keyword.startsWith(m + QLatin1Char(' '));
		}
		return !match;
	}

	void processCompoundKeyword(ParseTree& t, Node* target, int& tokenID, const std::vector<int>& positions, int keywordCount)
	{
		if (static_cast<int>(positions.size()) < keywordCount)
			fail("Index was out of range.");
		Node* compound = t.saveNewElement(E::CompoundKeyword, QString(), target);
		QString text = extractTokensString(positions, keywordCount);
		while (!text.isEmpty() && text.back().isSpace())
			text.chop(1);
		compound->setAttr(A_SimpleText, text);
		appendNodesWithMapping(t, positions[0], positions[static_cast<size_t>(keywordCount - 1)], E::OtherKeyword, compound);
		tokenID = positions[static_cast<size_t>(keywordCount - 1)];
	}

	void appendNodesWithMapping(ParseTree& t, int from, int to, const QString& otherName, Node* target)
	{
		for (int i = from; i <= to; i++)
		{
			const Token& token = _tokens[i];
			t.saveNewElement(token.type == TokenType::OtherNode ? otherName : equivalentNodeName(token.type), token.value, target);
		}
	}

	QString extractTokensString(const std::vector<int>& positions, int count) const
	{
		QString s;
		for (int i = 0; i < count; i++)
		{
			const Token& token = _tokens[positions[static_cast<size_t>(i)]];
			s += token.type == TokenType::Comma ? QStringLiteral(",") : upper(token.value);
			s += QLatin1Char(' ');
		}
		return s;
	}

	std::vector<int> significantTokenPositions(int tokenID, int searchDistance) const
	{
		std::vector<int> positions;
		while (tokenID < _tokens.size() && static_cast<int>(positions.size()) < searchDistance)
		{
			const TokenType type = _tokens[tokenID].type;
			if (type != TokenType::OtherNode && type != TokenType::BracketQuotedName && type != TokenType::Comma)
				break;
			positions.push_back(tokenID);
			tokenID++;
			while (tokenID < _tokens.size()
				&& (_tokens[tokenID].type == TokenType::WhiteSpace || _tokens[tokenID].type == TokenType::SingleLineComment || _tokens[tokenID].type == TokenType::MultiLineComment))
				tokenID++;
		}
		return positions;
	}

	static bool isLatestTokenADdlDetailValue(ParseTree& t)
	{
		Node* latest = t.current()->lastContentChild();
		if (latest && (latest->name == E::OtherKeyword || latest->name == E::DataTypeKeyword || latest->name == E::CompoundKeyword))
		{
			const QString u = latest->name == E::CompoundKeyword ? latest->attr(A_SimpleText) : upper(latest->text);
			static const QStringList equal = {QStringLiteral("NVARCHAR"), QStringLiteral("VARCHAR"), QStringLiteral("DECIMAL"), QStringLiteral("DEC"),
				QStringLiteral("NUMERIC"), QStringLiteral("VARBINARY"), QStringLiteral("DEFAULT"), QStringLiteral("IDENTITY"), QStringLiteral("XML"),
				QStringLiteral("FLOAT"), QStringLiteral("DATETIMEOFFSET"), QStringLiteral("DATETIME2"), QStringLiteral("TIME")};
			return equal.contains(u) || u.endsWith(QLatin1String("VARYING")) || u.endsWith(QLatin1String("CHAR")) || u.endsWith(QLatin1String("CHARACTER"));
		}
		return false;
	}

	static bool isLatestTokenAComma(ParseTree& t)
	{
		Node* latest = t.current()->lastContentChild();
		return latest && latest->name == E::Comma;
	}

	static bool isLatestTokenAMiscName(ParseTree& t)
	{
		Node* latest = t.current()->lastContentChild();
		if (!latest)
			return false;
		const QString u = upper(latest->text);
		if (latest->name == E::BracketQuotedName)
			return true;
		static const QStringList excluded = {QStringLiteral("AND"), QStringLiteral("OR"), QStringLiteral("NOT"), QStringLiteral("BETWEEN"),
			QStringLiteral("LIKE"), QStringLiteral("CONTAINS"), QStringLiteral("EXISTS"), QStringLiteral("FREETEXT"), QStringLiteral("IN"),
			QStringLiteral("ALL"), QStringLiteral("SOME"), QStringLiteral("ANY"), QStringLiteral("FROM"), QStringLiteral("JOIN"), QStringLiteral("UNION"),
			QStringLiteral("UNION ALL"), QStringLiteral("USING"), QStringLiteral("AS")};
		return (latest->name == E::OtherNode || latest->name == E::FunctionKeyword)
			&& !(excluded.contains(u) || u.endsWith(QLatin1String(" JOIN")) || u.endsWith(QLatin1String(" APPLY")));
	}

	static bool isLineBreakingWhiteSpaceOrComment(const Token& token)
	{
		return (token.type == TokenType::WhiteSpace && hasLineBreak(token.value)) || token.type == TokenType::SingleLineComment;
	}

	bool isFollowedByLineBreakingWhiteSpaceOrSingleLineCommentOrEnd(int tokenID) const
	{
		int id = tokenID + 1;
		while (_tokens.size() >= id + 1)
		{
			if (_tokens[id].type == TokenType::SingleLineComment)
				return true;
			if (_tokens[id].type != TokenType::WhiteSpace)
				return false;
			if (hasLineBreak(_tokens[id].value))
				return true;
			id++;
		}
		return true;
	}

	Document& _doc;
	const TokenList& _tokens;
};

// ---------------------------------------------------------------------------------------------------------------
// BaseFormatterState and TSqlIdentityFormatter

class BaseState
{
public:
	explicit BaseState(const QString& newLine) : _newLine(newLine) {}
	virtual ~BaseState() = default;
	void addContentBase(const QString& content) { _out += content; }
	void addRaw(const QString& content) { _out += content; }
	void addLineBreakBase() { _out += _newLine; }
	const QString& output() const { return _out; }
	const QString& newLine() const { return _newLine; }

protected:
	QString _out;
	QString _newLine;
};

QString identityFormat(Node* tree, const QString& errorPrefix, const QString& newLine)
{
	BaseState state(newLine);
	if (tree->name == E::SqlRoot && tree->attr(A_ErrorFound) == QLatin1String("1"))
		state.addContentBase(errorPrefix);
	std::function<void(Node*)> process = [&](Node* e) {
		const QString& n = e->name;
		if (n == E::DdlDetailParens || n == E::DdlParens || n == E::FunctionParens || n == E::InParens || n == E::ExpressionParens || n == E::SelectionTargetParens)
		{
			state.addContentBase(QStringLiteral("("));
			for (Node* c : e->children)
				process(c);
			state.addContentBase(QStringLiteral(")"));
		}
		else if (n == E::CommentMultiLine)
			state.addContentBase(QStringLiteral("/*") + e->text + QStringLiteral("*/"));
		else if (n == E::CommentSingleLine)
			state.addContentBase(QStringLiteral("--") + e->text);
		else if (n == E::CommentSingleLineCStyle)
			state.addContentBase(QStringLiteral("//") + e->text);
		else if (n == E::String)
			state.addContentBase(QLatin1Char('\'') + QString(e->text).replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''));
		else if (n == E::NString)
			state.addContentBase(QStringLiteral("N'") + QString(e->text).replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''));
		else if (n == E::QuotedString)
			state.addContentBase(QLatin1Char('"') + QString(e->text).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'));
		else if (n == E::BracketQuotedName)
			state.addContentBase(QLatin1Char('[') + QString(e->text).replace(QLatin1Char(']'), QStringLiteral("]]")) + QLatin1Char(']'));
		else if (n == E::Comma || n == E::Period || n == E::Semicolon || n == E::Asterisk || n == E::EqualsSign || n == E::ScopeResolutionOperator
			|| n == E::AlphaOperator || n == E::OtherOperator || n == E::FunctionKeyword || n == E::OtherKeyword || n == E::DataTypeKeyword
			|| n == E::PseudoName || n == E::OtherNode || n == E::WhiteSpace || n == E::NumberValue || n == E::MonetaryValue || n == E::BinaryValue
			|| n == E::Label)
			state.addContentBase(e->text);
		else if (n == E::AndOperator || n == E::OrOperator)
		{
			Node* keyword = e->childByName(E::OtherKeyword);
			if (!keyword)
				fail("Object reference not set to an instance of an object.");
			state.addContentBase(keyword->text);
		}
		else
		{
			// every container (SqlRoot, SqlStatement, Clause, ... DDLReturns): its children
			static const QStringList containers = {E::SqlRoot, E::SqlStatement, E::SqlClause, E::BooleanExpression, E::DdlProceduralBlock, E::DdlOtherBlock,
				E::DdlDeclareBlock, E::CursorDeclaration, E::BeginEndBlock, E::TryBlock, E::CatchBlock, E::CaseStatement, E::CaseInput, E::CaseWhen,
				E::CaseThen, E::CaseElse, E::IfStatement, E::ElseClause, E::WhileLoop, E::DdlAsBlock, E::BetweenCondition, E::BetweenLowerBound,
				E::BetweenUpperBound, E::CteWithClause, E::CteAlias, E::CteAsBlock, E::CursorForBlock, E::CursorForOptions, E::TriggerCondition,
				E::CompoundKeyword, E::BeginTransaction, E::RollbackTransaction, E::SaveTransaction, E::CommitTransaction, E::BatchSeparator,
				E::SetOperatorClause, E::ContainerOpen, E::ContainerMultiStatement, E::ContainerSingleStatement, E::ContainerGeneralContent,
				E::ContainerClose, E::SelectionTarget, E::PermissionsBlock, E::PermissionsDetail, E::PermissionsTarget, E::PermissionsRecipient,
				E::DdlWithClause, E::MergeClause, E::MergeTarget, E::MergeUsing, E::MergeCondition, E::MergeWhen, E::MergeThen, E::MergeAction,
				E::JoinOnSection, E::DdlReturns};
			if (!containers.contains(n))
				fail("Unrecognized element in SQL Xml!");
			for (Node* c : e->children)
				process(c);
		}
	};
	process(tree);
	return state.output();
}

// ---------------------------------------------------------------------------------------------------------------
// TSqlObfuscatingFormatter, as TSqlStandardFormatter creates it (no random case, colors or line lengths, comments
// dropped, no keyword substitution): it minifies a [minify] region

class ObfuscatingState : public BaseState
{
public:
	using BaseState::BaseState;
	bool breakExpected = false, spaceExpectedForAnsiString = false, spaceExpectedForE = false, spaceExpectedForX = false,
		 spaceExpectedForPlusMinus = false, spaceExpected = false;

	void breakIfExpected()
	{
		if (breakExpected)
		{
			breakExpected = false;
			addLineBreakBase();
			setSpaceNoLongerExpected();
			_lineLength = 0;
		}
	}
	void spaceIfExpectedForAnsiString()
	{
		if (spaceExpectedForAnsiString)
		{
			addContentBase(QStringLiteral(" "));
			setSpaceNoLongerExpected();
		}
	}
	void spaceIfExpected()
	{
		if (spaceExpected)
		{
			addContentBase(QStringLiteral(" "));
			setSpaceNoLongerExpected();
		}
	}
	void add(const QString& content)
	{
		breakIfExpected();
		spaceIfExpected();
		const QString first = content.left(1);
		if (_lineLength > 0 && _lineLength + content.size() > 80)
		{
			breakExpected = true;
			breakIfExpected();
		}
		else if ((spaceExpectedForE && first.toLower() == QLatin1String("e")) || (spaceExpectedForX && first.toLower() == QLatin1String("x"))
			|| (spaceExpectedForPlusMinus && first == QLatin1String("+")) || (spaceExpectedForPlusMinus && first == QLatin1String("-")))
		{
			spaceExpected = true;
			spaceIfExpected();
		}
		_lineLength += static_cast<int>(content.size());
		addContentBase(content);
		setSpaceNoLongerExpected();
	}

private:
	void setSpaceNoLongerExpected()
	{
		spaceExpected = spaceExpectedForAnsiString = spaceExpectedForE = spaceExpectedForX = spaceExpectedForPlusMinus = false;
	}
	int _lineLength = 0;
};

QString obfuscatingFormat(Node* tree, const QString& errorPrefix, const QString& newLine)
{
	ObfuscatingState state(newLine);
	if (tree->name == E::SqlRoot && tree->attr(A_ErrorFound) == QLatin1String("1"))
		state.add(errorPrefix);
	std::function<void(Node*)> process = [&](Node* e) {
		const QString& n = e->name;
		auto children = [&] {
			for (Node* c : e->children)
				process(c);
		};
		if (n == E::DdlDetailParens || n == E::FunctionParens || n == E::InParens || n == E::DdlParens || n == E::ExpressionParens || n == E::SelectionTargetParens)
		{
			state.spaceExpected = false;
			state.add(QStringLiteral("("));
			children();
			state.spaceExpected = false;
			state.spaceExpectedForAnsiString = false;
			state.add(QStringLiteral(")"));
		}
		else if (n == E::WhiteSpace || n == E::CommentMultiLine || n == E::CommentSingleLine || n == E::CommentSingleLineCStyle)
		{
		}
		else if (n == E::BatchSeparator)
		{
			state.breakExpected = true;
			children();
			state.breakExpected = true;
		}
		else if (n == E::String)
		{
			state.spaceIfExpectedForAnsiString();
			state.spaceExpected = false;
			state.add(QLatin1Char('\'') + QString(e->text).replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''));
			state.spaceExpectedForAnsiString = true;
		}
		else if (n == E::NString)
		{
			state.add(QStringLiteral("N'") + QString(e->text).replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''));
			state.spaceExpectedForAnsiString = true;
		}
		else if (n == E::BracketQuotedName)
		{
			state.spaceExpected = false;
			state.add(QLatin1Char('[') + QString(e->text).replace(QLatin1Char(']'), QStringLiteral("]]")) + QLatin1Char(']'));
		}
		else if (n == E::QuotedString)
		{
			state.spaceExpected = false;
			state.add(QLatin1Char('"') + QString(e->text).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'));
		}
		else if (n == E::Comma || n == E::Period || n == E::Semicolon || n == E::ScopeResolutionOperator || n == E::Asterisk || n == E::EqualsSign || n == E::OtherOperator)
		{
			state.spaceExpected = false;
			state.add(e->text);
		}
		else if (n == E::CompoundKeyword)
		{
			state.add(e->attr(A_SimpleText));
			state.spaceExpected = true;
		}
		else if (n == E::Label)
		{
			state.add(e->text);
			state.breakExpected = true;
		}
		else if (n == E::OtherKeyword || n == E::AlphaOperator || n == E::DataTypeKeyword || n == E::PseudoName || n == E::BinaryValue)
		{
			state.add(e->text);
			state.spaceExpected = true;
		}
		else if (n == E::NumberValue)
		{
			state.add(e->text);
			if (!e->text.toLower().contains(QLatin1Char('e')))
			{
				state.spaceExpectedForE = true;
				if (e->text == QLatin1String("0"))
					state.spaceExpectedForX = true;
			}
		}
		else if (n == E::MonetaryValue)
		{
			if (e->text.left(1) != QLatin1String("$"))
				state.spaceExpected = false;
			state.add(e->text);
			if (e->text.size() == 1)
				state.spaceExpectedForPlusMinus = true;
		}
		else if (n == E::OtherNode || n == E::FunctionKeyword)
		{
			state.add(e->text);
			state.spaceExpected = true;
		}
		else
		{
			static const QStringList containers = {E::SqlRoot, E::SqlStatement, E::SqlClause, E::SetOperatorClause, E::DdlProceduralBlock, E::DdlOtherBlock,
				E::DdlDeclareBlock, E::CursorDeclaration, E::BeginTransaction, E::SaveTransaction, E::CommitTransaction, E::RollbackTransaction,
				E::ContainerOpen, E::ContainerClose, E::WhileLoop, E::IfStatement, E::SelectionTarget, E::ContainerGeneralContent, E::CteWithClause,
				E::PermissionsBlock, E::PermissionsDetail, E::MergeClause, E::MergeTarget, E::CaseInput, E::BooleanExpression, E::BetweenLowerBound,
				E::BetweenUpperBound, E::ContainerSingleStatement, E::ContainerMultiStatement, E::MergeAction, E::PermissionsTarget,
				E::PermissionsRecipient, E::DdlWithClause, E::MergeCondition, E::MergeThen, E::JoinOnSection, E::CteAlias, E::ElseClause, E::DdlAsBlock,
				E::CursorForBlock, E::TriggerCondition, E::CursorForOptions, E::CteAsBlock, E::DdlReturns, E::MergeUsing, E::MergeWhen,
				E::BetweenCondition, E::BeginEndBlock, E::TryBlock, E::CatchBlock, E::CaseStatement, E::CaseWhen, E::CaseThen, E::CaseElse,
				E::AndOperator, E::OrOperator};
			if (!containers.contains(n))
				fail("Unrecognized element in SQL Xml!");
			children();
		}
	};
	process(tree);
	state.breakIfExpected();
	return state.output();
}

// ---------------------------------------------------------------------------------------------------------------
// TSqlStandardFormatter

enum class SpecialRegion
{
	NoFormat = 1,
	Minify = 2
};

class StandardState : public BaseState
{
public:
	StandardState(const QString& newLine, const QString& indentString, int spacesPerTab, int maxLineWidth, int initialIndentLevel)
		: BaseState(newLine), indentLevel(initialIndentLevel), _indentString(indentString), _maxLineWidth(maxLineWidth)
	{
		const int tabCount = static_cast<int>(indentString.count(QLatin1Char('\t')));
		_indentLength = static_cast<int>(indentString.size()) + tabCount * (spacesPerTab - 1);
	}
	explicit StandardState(const StandardState& source)
		: BaseState(source._newLine), indentLevel(source.indentLevel), _indentString(source._indentString), _indentLength(source._indentLength),
		  _maxLineWidth(source._maxLineWidth)
	{
		currentLineLength = indentLevel * _indentLength;
		currentLineHasContent = source.currentLineHasContent;
	}

	bool statementBreakExpected = false;
	bool breakExpected = false;
	bool wordSeparatorExpected = false;
	bool sourceBreakPending = false;
	int additionalBreaksExpected = 0;
	bool unIndentInitialBreak = false;
	int indentLevel = 0;
	int currentLineLength = 0;
	bool currentLineHasContent = false;
	std::optional<SpecialRegion> specialRegionActive;
	Node* regionStartNode = nullptr;

	bool startsWithBreak() const
	{
		for (const QChar c : _out)
		{
			if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
				return true;
			if (!c.isSpace())
				return false;
		}
		return false;
	}
	bool outputContainsLineBreak() const { return hasLineBreak(_out); }

	// AddOutputContent(string): nothing at all inside a special region
	void addContent(const QString& content)
	{
		if (!specialRegionActive)
			addContentClass(content);
	}
	// AddOutputContent(string, string htmlClassName)
	void addContentClass(const QString& content)
	{
		if (currentLineHasContent && content.size() + currentLineLength > _maxLineWidth)
			breakToNextLine();
		if (!specialRegionActive)
			addContentBase(content);
		currentLineHasContent = true;
		currentLineLength += static_cast<int>(content.size());
	}
	void addLineBreak()
	{
		if (!specialRegionActive)
			addLineBreakBase();
		currentLineLength = 0;
		currentLineHasContent = false;
	}
	void addSpace()
	{
		if (!specialRegionActive)
			_out += QLatin1Char(' ');
	}
	void indent(int level)
	{
		for (int i = 0; i < level; i++)
		{
			if (!specialRegionActive)
				addContentBase(_indentString);
			currentLineLength += _indentLength;
		}
	}
	void breakToNextLine()
	{
		addLineBreak();
		indent(indentLevel);
		breakExpected = false;
		sourceBreakPending = false;
		wordSeparatorExpected = false;
	}
	void assimilate(const StandardState& partial)
	{
		currentLineLength += partial.currentLineLength;
		currentLineHasContent = currentLineHasContent || partial.currentLineHasContent;
		if (!specialRegionActive)
			_out += partial.output();
	}
	StandardState& incrementIndent()
	{
		indentLevel++;
		return *this;
	}
	StandardState& decrementIndent()
	{
		indentLevel--;
		return *this;
	}
	void setRecentKeyword(const QString& keyword)
	{
		if (!_recentKeywords.count(indentLevel))
			_recentKeywords[indentLevel] = upper(keyword);
	}
	QString recentKeyword() const
	{
		const auto it = _recentKeywords.lower_bound(indentLevel); // the smallest level >= the current one
		return it == _recentKeywords.end() ? QString() : it->second;
	}
	void resetKeywords() { _recentKeywords.erase(_recentKeywords.lower_bound(indentLevel), _recentKeywords.end()); }

private:
	QString _indentString;
	int _indentLength = 0;
	int _maxLineWidth = 999;
	std::map<int, QString> _recentKeywords;
};

const QHash<QString, QString>& standardKeywordRemapping()
{
	static const QHash<QString, QString> map = {{QStringLiteral("PROC"), QStringLiteral("PROCEDURE")},
		{QStringLiteral("LEFT OUTER JOIN"), QStringLiteral("LEFT JOIN")}, {QStringLiteral("RIGHT OUTER JOIN"), QStringLiteral("RIGHT JOIN")},
		{QStringLiteral("FULL OUTER JOIN"), QStringLiteral("FULL JOIN")}, {QStringLiteral("JOIN"), QStringLiteral("INNER JOIN")},
		{QStringLiteral("TRAN"), QStringLiteral("TRANSACTION")}, {QStringLiteral("BEGIN TRAN"), QStringLiteral("BEGIN TRANSACTION")},
		{QStringLiteral("COMMIT TRAN"), QStringLiteral("COMMIT TRANSACTION")}, {QStringLiteral("ROLLBACK TRAN"), QStringLiteral("ROLLBACK TRANSACTION")},
		{QStringLiteral("BINARY VARYING"), QStringLiteral("VARBINARY")}, {QStringLiteral("CHAR VARYING"), QStringLiteral("VARCHAR")},
		{QStringLiteral("CHARACTER"), QStringLiteral("CHAR")}, {QStringLiteral("CHARACTER VARYING"), QStringLiteral("VARCHAR")},
		{QStringLiteral("DEC"), QStringLiteral("DECIMAL")}, {QStringLiteral("DOUBLE PRECISION"), QStringLiteral("FLOAT")},
		{QStringLiteral("INTEGER"), QStringLiteral("INT")}, {QStringLiteral("NATIONAL CHARACTER"), QStringLiteral("NCHAR")},
		{QStringLiteral("NATIONAL CHAR"), QStringLiteral("NCHAR")}, {QStringLiteral("NATIONAL CHARACTER VARYING"), QStringLiteral("NVARCHAR")},
		{QStringLiteral("NATIONAL CHAR VARYING"), QStringLiteral("NVARCHAR")}, {QStringLiteral("NATIONAL TEXT"), QStringLiteral("NTEXT")},
		{QStringLiteral("OUT"), QStringLiteral("OUTPUT")}};
	return map;
}

class StandardFormatter
{
public:
	StandardFormatter(Document& doc, const Options& options, const QString& errorPrefix, const QString& newLine)
		: _doc(doc), _o(options), _errorPrefix(errorPrefix), _newLine(newLine)
	{
	}

	QString format(Node* tree)
	{
		StandardState state(_newLine, _o.indentString, _o.spacesPerTab, _o.maxLineWidth, 0);
		if (tree->name == E::SqlRoot && tree->attr(A_ErrorFound) == QLatin1String("1"))
			state.addContent(_errorPrefix);
		processList(tree->children, state);
		breakAsExpected(state);
		if (state.specialRegionActive == SpecialRegion::NoFormat)
		{
			Node* skipped = extractStructureBetween(_doc, state.regionStartNode, tree);
			state.addRaw(identity(skipped));
		}
		else if (state.specialRegionActive == SpecialRegion::Minify)
		{
			Node* skipped = extractStructureBetween(_doc, state.regionStartNode, tree);
			state.addRaw(minify(skipped));
		}
		return state.output();
	}

private:
	QString identity(Node* n) const { return n ? identityFormat(n, QStringLiteral("--WARNING! ERRORS ENCOUNTERED DURING SQL PARSING!") + _newLine, _newLine) : QString(); }
	QString minify(Node* n) const { return n ? obfuscatingFormat(n, QStringLiteral("--WARNING! ERRORS ENCOUNTERED DURING SQL PARSING!") + _newLine, _newLine) : QString(); }

	void processList(const std::vector<Node*>& list, StandardState& state)
	{
		for (Node* n : std::vector<Node*>(list))
			process(n, state);
	}

	void process(Node* e, StandardState& state)
	{
		if (!e)
			fail("Object reference not set to an instance of an object.");
		const int initialIndent = state.indentLevel;
		const QString& n = e->name;
		if (n == E::SqlStatement)
		{
			separateStatements(e, state);
			state.resetKeywords();
			processList(e->children, state);
			state.statementBreakExpected = true;
		}
		else if (n == E::SqlClause)
		{
			state.unIndentInitialBreak = true;
			processList(e->children, state.incrementIndent());
			state.decrementIndent();
			if (_o.newClauseLineBreaks > 0)
				state.breakExpected = true;
			if (_o.newClauseLineBreaks > 1)
				state.additionalBreaksExpected = _o.newClauseLineBreaks - 1;
		}
		else if (n == E::SetOperatorClause)
		{
			state.decrementIndent();
			state.breakToNextLine();
			state.breakToNextLine();
			processList(e->children, state.incrementIndent());
			state.breakExpected = true;
			state.additionalBreaksExpected = 1;
		}
		else if (n == E::BatchSeparator)
		{
			state.breakToNextLine();
			processList(e->children, state);
			state.breakExpected = true;
		}
		else if (n == E::DdlProceduralBlock || n == E::DdlOtherBlock || n == E::DdlDeclareBlock || n == E::CursorDeclaration || n == E::BeginTransaction
			|| n == E::SaveTransaction || n == E::CommitTransaction || n == E::RollbackTransaction || n == E::ContainerOpen || n == E::ContainerClose
			|| n == E::WhileLoop || n == E::IfStatement || n == E::SelectionTarget || n == E::ContainerGeneralContent || n == E::CteWithClause
			|| n == E::PermissionsBlock || n == E::PermissionsDetail || n == E::MergeClause || n == E::MergeTarget)
			processList(e->children, state);
		else if (n == E::CaseInput || n == E::BooleanExpression || n == E::BetweenLowerBound || n == E::BetweenUpperBound)
		{
			separateWords(state);
			processList(e->children, state);
		}
		else if (n == E::ContainerSingleStatement || n == E::ContainerMultiStatement || n == E::MergeAction)
		{
			bool singleStatementIsIf = false;
			for (Node* statement : e->childrenByName(E::SqlStatement))
				for (Node* clause : statement->childrenByName(E::SqlClause))
					if (!clause->childrenByName(E::IfStatement).empty())
						singleStatementIsIf = true;
			const bool elseIf = singleStatementIsIf && e->parent && e->parent->name == E::ElseClause;
			if (elseIf)
				state.decrementIndent();
			else
				state.breakExpected = true;
			processList(e->children, state);
			if (elseIf)
				state.incrementIndent();
			state.statementBreakExpected = false;
			state.unIndentInitialBreak = false;
		}
		else if (n == E::PermissionsTarget || n == E::PermissionsRecipient || n == E::DdlWithClause || n == E::MergeCondition || n == E::MergeThen)
		{
			state.breakExpected = true;
			state.unIndentInitialBreak = true;
			processList(e->children, state.incrementIndent());
			state.decrementIndent();
		}
		else if (n == E::JoinOnSection)
		{
			if (_o.breakJoinOnSections)
				state.breakExpected = true;
			processList(e->childrenByName(E::ContainerOpen), state);
			if (_o.breakJoinOnSections)
				state.incrementIndent();
			processList(e->childrenByName(E::ContainerGeneralContent), state);
			if (_o.breakJoinOnSections)
				state.decrementIndent();
		}
		else if (n == E::CteAlias)
		{
			state.unIndentInitialBreak = true;
			processList(e->children, state);
		}
		else if (n == E::ElseClause)
		{
			processList(e->childrenByName(E::ContainerOpen), state.decrementIndent());
			processList(e->childrenByName(E::ContainerSingleStatement), state.incrementIndent());
		}
		else if (n == E::DdlAsBlock || n == E::CursorForBlock)
		{
			state.breakExpected = true;
			processList(e->childrenByName(E::ContainerOpen), state.decrementIndent());
			state.breakExpected = true;
			processList(e->childrenByName(E::ContainerGeneralContent), state);
			state.incrementIndent();
		}
		else if (n == E::TriggerCondition)
		{
			state.decrementIndent();
			state.breakToNextLine();
			processList(e->children, state.incrementIndent());
		}
		else if (n == E::CursorForOptions || n == E::CteAsBlock)
		{
			state.breakExpected = true;
			processList(e->childrenByName(E::ContainerOpen), state.decrementIndent());
			processList(e->childrenByName(E::ContainerGeneralContent), state.incrementIndent());
		}
		else if (n == E::DdlReturns || n == E::MergeUsing || n == E::MergeWhen)
		{
			state.breakExpected = true;
			state.unIndentInitialBreak = true;
			processList(e->children, state);
		}
		else if (n == E::BetweenCondition)
		{
			processList(e->childrenByName(E::ContainerOpen), state);
			state.incrementIndent();
			processList(e->childrenByName(E::BetweenLowerBound), state.incrementIndent());
			if (_o.expandBetweenConditions)
				state.breakExpected = true;
			processList(e->childrenByName(E::ContainerClose), state.decrementIndent());
			processList(e->childrenByName(E::BetweenUpperBound), state.incrementIndent());
			state.decrementIndent();
			state.decrementIndent();
		}
		else if (n == E::DdlDetailParens || n == E::FunctionParens)
		{
			state.wordSeparatorExpected = false;
			breakAsExpected(state);
			state.addContentClass(formatOperator(QStringLiteral("(")));
			processList(e->children, state.incrementIndent());
			state.decrementIndent();
			breakAsExpected(state);
			state.addContentClass(formatOperator(QStringLiteral(")")));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::DdlParens || n == E::ExpressionParens || n == E::SelectionTargetParens || n == E::InParens)
		{
			separateWords(state);
			const bool indents = n == E::ExpressionParens || n == E::InParens;
			if (indents)
				state.incrementIndent();
			state.addContentClass(formatOperator(QStringLiteral("(")));
			StandardState inner(state);
			processList(e->children, inner);
			if (inner.breakExpected || inner.outputContainsLineBreak())
			{
				if (!inner.startsWithBreak())
					state.breakToNextLine();
				state.assimilate(inner);
				state.breakToNextLine();
			}
			else
				state.assimilate(inner);
			state.addContentClass(formatOperator(QStringLiteral(")")));
			if (indents)
				state.decrementIndent();
			state.wordSeparatorExpected = true;
		}
		else if (n == E::BeginEndBlock || n == E::TryBlock || n == E::CatchBlock)
		{
			const bool inSingle = e->parent && e->parent->name == E::SqlClause && e->parent->parent && e->parent->parent->name == E::SqlStatement
				&& e->parent->parent->parent && e->parent->parent->parent->name == E::ContainerSingleStatement;
			if (inSingle)
				state.decrementIndent();
			processList(e->childrenByName(E::ContainerOpen), state);
			processList(e->childrenByName(E::ContainerMultiStatement), state);
			state.decrementIndent();
			state.breakExpected = true;
			processList(e->childrenByName(E::ContainerClose), state);
			state.incrementIndent();
			if (inSingle)
				state.incrementIndent();
		}
		else if (n == E::CaseStatement)
		{
			processList(e->childrenByName(E::ContainerOpen), state);
			state.incrementIndent();
			processList(e->childrenByName(E::CaseInput), state);
			processList(e->childrenByName(E::CaseWhen), state);
			processList(e->childrenByName(E::CaseElse), state);
			if (_o.expandCaseStatements)
				state.breakExpected = true;
			processList(e->childrenByName(E::ContainerClose), state);
			state.decrementIndent();
		}
		else if (n == E::CaseWhen || n == E::CaseThen || n == E::CaseElse)
		{
			if (_o.expandCaseStatements)
				state.breakExpected = true;
			processList(e->childrenByName(E::ContainerOpen), state);
			processList(e->childrenByName(E::ContainerGeneralContent), state.incrementIndent());
			processList(e->childrenByName(E::CaseThen), state);
			state.decrementIndent();
		}
		else if (n == E::AndOperator || n == E::OrOperator)
		{
			if (_o.expandBooleanExpressions)
				state.breakExpected = true;
			process(e->childByName(E::OtherKeyword), state);
		}
		else if (n == E::CommentMultiLine || n == E::CommentSingleLine || n == E::CommentSingleLineCStyle)
			comment(e, state);
		else if (n == E::String || n == E::NString)
		{
			separateWords(state);
			const QString quoted = QString(e->text).replace(QLatin1Char('\''), QStringLiteral("''"));
			state.addContentClass((n == E::NString ? QStringLiteral("N'") : QStringLiteral("'")) + quoted + QLatin1Char('\''));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::BracketQuotedName)
		{
			separateWords(state);
			state.addContent(QLatin1Char('[') + QString(e->text).replace(QLatin1Char(']'), QStringLiteral("]]")) + QLatin1Char(']'));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::QuotedString)
		{
			separateWords(state);
			state.addContent(QLatin1Char('"') + QString(e->text).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::Comma)
		{
			const QString& parent = e->parent ? e->parent->name : QString();
			const bool expand = (_o.expandCommaLists && !(parent == E::DdlDetailParens || parent == E::FunctionParens || parent == E::InParens))
				|| (_o.expandInLists && parent == E::InParens);
			if (_o.trailingCommas)
			{
				breakAsExpected(state);
				state.addContentClass(formatOperator(QStringLiteral(",")));
				if (expand)
					state.breakExpected = true;
				else
					state.wordSeparatorExpected = true;
			}
			else if (expand)
			{
				state.breakToNextLine();
				state.addContentClass(formatOperator(QStringLiteral(",")));
				if (_o.spaceAfterExpandedComma)
					state.wordSeparatorExpected = true;
			}
			else
			{
				breakAsExpected(state);
				state.addContentClass(formatOperator(QStringLiteral(",")));
				state.wordSeparatorExpected = true;
			}
		}
		else if (n == E::Period || n == E::Semicolon || n == E::ScopeResolutionOperator)
		{
			state.wordSeparatorExpected = false;
			breakAsExpected(state);
			state.addContentClass(formatOperator(e->text));
		}
		else if (n == E::Asterisk || n == E::EqualsSign || n == E::AlphaOperator || n == E::OtherOperator)
		{
			separateWords(state);
			state.addContentClass(formatOperator(e->text));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::CompoundKeyword)
		{
			separateWords(state);
			state.setRecentKeyword(e->attr(A_SimpleText));
			state.addContentClass(formatKeyword(e->attr(A_SimpleText)));
			state.wordSeparatorExpected = true;
			processList(e->commentChildren(), state.incrementIndent());
			state.decrementIndent();
			state.wordSeparatorExpected = true;
		}
		else if (n == E::OtherKeyword || n == E::DataTypeKeyword)
		{
			separateWords(state);
			state.setRecentKeyword(e->text);
			state.addContentClass(formatKeyword(e->text));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::PseudoName)
		{
			separateWords(state);
			state.addContentClass(formatKeyword(e->text));
			state.wordSeparatorExpected = true;
		}
		else if (n == E::FunctionKeyword)
		{
			separateWords(state);
			state.setRecentKeyword(e->text);
			state.addContentClass(e->text);
			state.wordSeparatorExpected = true;
		}
		else if (n == E::OtherNode || n == E::MonetaryValue || n == E::Label)
		{
			separateWords(state);
			state.addContent(e->text);
			state.wordSeparatorExpected = true;
		}
		else if (n == E::NumberValue)
		{
			separateWords(state);
			state.addContent(e->text.toLower());
			state.wordSeparatorExpected = true;
		}
		else if (n == E::BinaryValue)
		{
			separateWords(state);
			state.addContent(QStringLiteral("0x"));
			state.addContent(e->text.mid(2).toUpper());
			state.wordSeparatorExpected = true;
		}
		else if (n == E::WhiteSpace)
		{
			if (hasLineBreak(e->text))
				state.sourceBreakPending = true;
		}
		else
			fail("Unrecognized element in SQL Xml!");
		if (initialIndent != state.indentLevel)
			fail("Messed up the indenting!! Check code/stack or panic!");
	}

	void comment(Node* e, StandardState& state)
	{
		const QString u = upper(e->text);
		const bool multi = e->name == E::CommentMultiLine;
		if (state.specialRegionActive == SpecialRegion::NoFormat && u.contains(QLatin1String("[/NOFORMAT]")))
		{
			Node* skipped = extractStructureBetween(_doc, state.regionStartNode, e);
			if (skipped)
			{
				state.addRaw(identity(skipped));
				state.wordSeparatorExpected = false;
				state.breakExpected = false;
			}
			state.specialRegionActive.reset();
			state.regionStartNode = nullptr;
		}
		else if (state.specialRegionActive == SpecialRegion::Minify && u.contains(QLatin1String("[/MINIFY]")))
		{
			Node* skipped = extractStructureBetween(_doc, state.regionStartNode, e);
			if (skipped)
			{
				state.addRaw(minify(skipped));
				state.wordSeparatorExpected = false;
				state.breakExpected = false;
			}
			state.specialRegionActive.reset();
			state.regionStartNode = nullptr;
		}
		separateComment(state);
		if (multi)
		{
			state.addContentClass(QStringLiteral("/*") + e->text + QStringLiteral("*/"));
			Node* next = e->nextSibling();
			if ((e->parent && e->parent->name == E::SqlStatement) || (next && next->name == E::WhiteSpace && hasLineBreak(next->text)))
				state.breakExpected = true;
			else
				state.wordSeparatorExpected = true;
		}
		else
		{
			state.addContentClass((e->name == E::CommentSingleLine ? QStringLiteral("--") : QStringLiteral("//")) + QString(e->text).remove(QLatin1Char('\r')).remove(QLatin1Char('\n')));
			state.breakExpected = true;
			state.sourceBreakPending = true;
		}
		if (!state.specialRegionActive && u.contains(QLatin1String("[NOFORMAT]")))
		{
			if (!multi)
				state.addLineBreak();
			state.specialRegionActive = SpecialRegion::NoFormat;
			state.regionStartNode = e;
		}
		else if (!state.specialRegionActive && u.contains(QLatin1String("[MINIFY]")))
		{
			if (!multi)
				state.addLineBreak();
			state.specialRegionActive = SpecialRegion::Minify;
			state.regionStartNode = e;
		}
	}

	QString formatKeyword(const QString& keyword) const
	{
		QString out = keyword;
		if (_o.keywordStandardization)
			out = standardKeywordRemapping().value(upper(keyword), keyword);
		return _o.uppercaseKeywords ? out.toUpper() : out.toLower();
	}

	QString formatOperator(const QString& op) const { return _o.uppercaseKeywords ? op.toUpper() : op.toLower(); }

	void separateStatements(Node* e, StandardState& state)
	{
		if (!state.statementBreakExpected)
			return;
		Node* starter = firstSemanticElementChild(e);
		const QString recent = state.recentKeyword();
		const bool sameKind = starter && starter->name == E::OtherKeyword && !recent.isNull()
			&& ((upper(starter->text) == QLatin1String("SET") && recent == QLatin1String("SET"))
				|| (upper(starter->text) == QLatin1String("DECLARE") && recent == QLatin1String("DECLARE"))
				|| (upper(starter->text) == QLatin1String("PRINT") && recent == QLatin1String("PRINT")));
		for (int i = sameKind ? _o.newClauseLineBreaks : _o.newStatementLineBreaks; i > 0; i--)
			state.addLineBreak();
		state.indent(state.indentLevel);
		state.breakExpected = false;
		state.additionalBreaksExpected = 0;
		state.sourceBreakPending = false;
		state.statementBreakExpected = false;
		state.wordSeparatorExpected = false;
	}

	static Node* firstSemanticElementChild(Node* e)
	{
		Node* target = nullptr;
		while (e)
		{
			target = e->firstContentChild();
			e = target && isNonSemanticContent(target->name) ? target : nullptr;
		}
		return target;
	}

	void separateWords(StandardState& state)
	{
		if (state.breakExpected || state.additionalBreaksExpected > 0)
		{
			const bool wasUnIndent = state.unIndentInitialBreak;
			if (wasUnIndent)
				state.decrementIndent();
			breakAsExpected(state);
			if (wasUnIndent)
				state.incrementIndent();
		}
		else if (state.wordSeparatorExpected)
			state.addSpace();
		state.unIndentInitialBreak = false;
		state.sourceBreakPending = false;
		state.wordSeparatorExpected = false;
	}

	void separateComment(StandardState& state)
	{
		if (state.currentLineHasContent && state.sourceBreakPending)
		{
			state.breakExpected = true;
			breakAsExpected(state);
		}
		else if (state.wordSeparatorExpected)
			state.addSpace();
		state.sourceBreakPending = false;
		state.wordSeparatorExpected = false;
	}

	static void breakAsExpected(StandardState& state)
	{
		if (state.breakExpected)
			state.breakToNextLine();
		while (state.additionalBreaksExpected > 0)
		{
			state.breakToNextLine();
			state.additionalBreaksExpected--;
		}
	}

	Document& _doc;
	const Options& _o;
	QString _errorPrefix;
	QString _newLine;
};

bool toBool(const QString& value, bool& out)
{
	const QString v = value.trimmed();
	if (v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
		out = true;
	else if (v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
		out = false;
	else
		return false;
	return true;
}

bool toInt(const QString& value, int& out)
{
	bool ok = false;
	const int v = value.trimmed().toInt(&ok);
	if (ok)
		out = v;
	return ok;
}

QString boolText(bool b)
{
	return b ? QStringLiteral("True") : QStringLiteral("False");
}
} // namespace

void Options::setIndentString(const QString& value)
{
	indentString = QString(value).replace(QLatin1String("\\t"), QLatin1String("\t")).replace(QLatin1String("\\s"), QLatin1String(" "));
}

bool Options::parse(const QString& serialized, QString* error)
{
	if (serialized.isEmpty())
		return true;
	for (const QString& kvp : serialized.split(QLatin1Char(',')))
	{
		const QStringList pair = kvp.split(QLatin1Char('='));
		if (pair.size() < 2)
		{
			if (error)
				*error = QStringLiteral("Index was outside the bounds of the array.");
			return false;
		}
		const QString& key = pair[0];
		const QString& value = pair[1];
		bool ok = true;
		if (key == QLatin1String("IndentString"))
			setIndentString(value);
		else if (key == QLatin1String("SpacesPerTab"))
			ok = toInt(value, spacesPerTab);
		else if (key == QLatin1String("MaxLineWidth"))
			ok = toInt(value, maxLineWidth);
		else if (key == QLatin1String("ExpandCommaLists"))
			ok = toBool(value, expandCommaLists);
		else if (key == QLatin1String("TrailingCommas"))
			ok = toBool(value, trailingCommas);
		else if (key == QLatin1String("SpaceAfterExpandedComma"))
			ok = toBool(value, spaceAfterExpandedComma);
		else if (key == QLatin1String("ExpandBooleanExpressions"))
			ok = toBool(value, expandBooleanExpressions);
		else if (key == QLatin1String("ExpandBetweenConditions"))
			ok = toBool(value, expandBetweenConditions);
		else if (key == QLatin1String("ExpandCaseStatements"))
			ok = toBool(value, expandCaseStatements);
		else if (key == QLatin1String("UppercaseKeywords"))
			ok = toBool(value, uppercaseKeywords);
		else if (key == QLatin1String("BreakJoinOnSections"))
			ok = toBool(value, breakJoinOnSections);
		else if (key == QLatin1String("HTMLColoring"))
			ok = toBool(value, htmlColoring);
		else if (key == QLatin1String("KeywordStandardization"))
			ok = toBool(value, keywordStandardization);
		else if (key == QLatin1String("ExpandInLists"))
			ok = toBool(value, expandInLists);
		else if (key == QLatin1String("NewClauseLineBreaks"))
			ok = toInt(value, newClauseLineBreaks);
		else if (key == QLatin1String("NewStatementLineBreaks"))
			ok = toInt(value, newStatementLineBreaks);
		else
		{
			if (error)
				*error = QStringLiteral("Unknown option: ") + key;
			return false;
		}
		if (!ok)
		{
			if (error)
				*error = QStringLiteral("Invalid value for %1: %2").arg(key, value);
			return false;
		}
	}
	return true;
}

QString Options::toSerializedString() const
{
	const Options d;
	QStringList overrides;
	auto add = [&overrides](const char* key, const QString& value) { overrides << QString::fromLatin1(key) + QLatin1Char('=') + value; };
	if (indentString != d.indentString)
		add("IndentString", indentString);
	if (spacesPerTab != d.spacesPerTab)
		add("SpacesPerTab", QString::number(spacesPerTab));
	if (maxLineWidth != d.maxLineWidth)
		add("MaxLineWidth", QString::number(maxLineWidth));
	if (expandCommaLists != d.expandCommaLists)
		add("ExpandCommaLists", boolText(expandCommaLists));
	if (trailingCommas != d.trailingCommas)
		add("TrailingCommas", boolText(trailingCommas));
	if (spaceAfterExpandedComma != d.spaceAfterExpandedComma)
		add("SpaceAfterExpandedComma", boolText(spaceAfterExpandedComma));
	if (expandBooleanExpressions != d.expandBooleanExpressions)
		add("ExpandBooleanExpressions", boolText(expandBooleanExpressions));
	if (expandBetweenConditions != d.expandBetweenConditions)
		add("ExpandBetweenConditions", boolText(expandBetweenConditions));
	if (expandCaseStatements != d.expandCaseStatements)
		add("ExpandCaseStatements", boolText(expandCaseStatements));
	if (uppercaseKeywords != d.uppercaseKeywords)
		add("UppercaseKeywords", boolText(uppercaseKeywords));
	if (breakJoinOnSections != d.breakJoinOnSections)
		add("BreakJoinOnSections", boolText(breakJoinOnSections));
	if (htmlColoring != d.htmlColoring)
		add("HTMLColoring", boolText(htmlColoring));
	if (keywordStandardization != d.keywordStandardization)
		add("KeywordStandardization", boolText(keywordStandardization));
	if (expandInLists != d.expandInLists)
		add("ExpandInLists", boolText(expandInLists));
	if (newClauseLineBreaks != d.newClauseLineBreaks)
		add("NewClauseLineBreaks", QString::number(newClauseLineBreaks));
	if (newStatementLineBreaks != d.newStatementLineBreaks)
		add("NewStatementLineBreaks", QString::number(newStatementLineBreaks));
	return overrides.join(QLatin1Char(','));
}

QString format(const QString& sql, const Options& options, const QString& errorPrefix, const QString& newLine, bool* errorsEncountered)
{
	Document doc;
	const TokenList tokens = Tokenizer(sql).run();
	Node* tree = Parser(doc, tokens).parse();
	if (errorsEncountered)
		*errorsEncountered = tree->attr(A_ErrorFound) == QLatin1String("1");
	return StandardFormatter(doc, options, errorPrefix, newLine).format(tree);
}
} // namespace pmtsf
