// The series of points of Graph Builder: tables of numbers in a text and the formulas fitted to them. MIT (see LICENSE).
#pragma once

#include <QPointF>
#include <QString>
#include <QVector>

namespace gb
{

struct Table
{
	QString name; // from the header
	QVector<QPointF> points;
	int skipped = 0; // lines that are no points
};

QVector<Table> parseTables(const QString& text); // a blank line or a new header starts another one

struct Fit
{
	QString text;  // the formula; empty: error says why
	QString error;
	QString quality;
	QString note;
};

// kind: line, poly (degree 2 to 5), exp, power, log
Fit fitSeries(const QVector<QPointF>& points, const QString& kind, int degree, int decimals);

}
