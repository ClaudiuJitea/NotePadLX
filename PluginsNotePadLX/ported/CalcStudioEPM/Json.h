// JSON that is written back as it was read. GPL v3, see CalcStudioEPM.cpp.
//
// NPLX: own class instead of QJsonDocument, which sorts the keys and doesn't tell 1 from 1.0: the options of the
//       Auto Predict jobs go back to EPM in the same order.

#pragma once

#include <vector>

#include "Base.h"

namespace calc
{

class Json
{
public:
	enum Kind { Null, Bool, Int, Float, String, Array, Object };
	Json() = default;
	Json(const QString& s) : kind(s.isNull() ? Null : String), text(s) {}
	static Json array(const QStringList& strings = {});
	static Json object();
	static Json number(const QString& n, bool whole);
	static Json boolean(bool b);
	static Json parse(const QString& s);         // throws EpmException

	Kind kind = Null;
	QString text;                                // of a string, number or bool
	std::vector<Json> items;                     // of an array or object
	QStringList keys;                            // of an object

	const Json* find(const QString& key) const;
	Json* find(const QString& key) { return const_cast<Json*>(static_cast<const Json*>(this)->find(key)); }
	Json& operator[](const QString& key);        // adds a null
	QString str(const char* key) const;          // null when missing or not a string or number
	QStringList strings(const char* key) const;  // the texts of an array
	std::vector<Json> objects(const char* key) const;
	QString write() const;                       // compact
	bool operator==(const Json& o) const;
	bool isNull() const { return kind == Null; }
};

} // namespace calc
