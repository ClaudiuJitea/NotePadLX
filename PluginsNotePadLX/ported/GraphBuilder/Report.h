// The report of Graph Builder: facts about the functions as Markdown (with the curve as SVG) and as a page. MIT.
#pragma once

#include "Graph.h"

#include <QColor>
#include <QStringList>

namespace gb
{

struct Look // what the report shows besides the numbers
{
	QVector<QColor> colors; // of the curves
	QColor dim, line, soft;
	int decimals = 6;
};

QString plainNumber(Real v, int decimals = 6); // no zeros at the end, never -0

QStringList roots(const Result& r, int curve);
QStringList monotony(const Result& r, int curve); // "from .. to up"
void areaAndMean(const Curve& c, Real& area, Real& mean);

QString markdownReport(const Result& r, const Look& look);
QString htmlReport(const Result& r, const Look& look);

}
