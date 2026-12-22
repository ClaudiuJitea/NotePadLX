// The calculation of Graph Builder: the points of the curves, their crossings and extrema. MIT license (see LICENSE).
#pragma once

#include "Expr.h"

#include <QString>
#include <QVector>

#include <atomic>
#include <memory>

namespace gb
{

struct Point
{
	Real x = 0, y = 0;
	Real t = 0; // the X or the angle that gave it
};

struct Task // what to calculate
{
	struct Curve
	{
		QString text;
		bool on = true;
	};
	QVector<Curve> curves;
	bool polar = false;
	double centerX = 0, centerY = 0, halfX = 10, halfY = 3.2; // the view
	double polarAngle = 360;                                  // degrees
	int width = 640, height = 360;                            // pixels
	int quality = 18;
	bool autoquality = true, precise = false, crossings = true, extremes = true;
	int calcTime = 5000, overlapTime = 1000; // ms
	int markSpacing = 14;                    // pixels
	double left() const { return centerX - halfX; }
	double right() const { return centerX + halfX; }
	double bottom() const { return centerY - halfY; }
	double top() const { return centerY + halfY; }
};

struct Curve
{
	std::shared_ptr<const Formula> formula; // null: switched off or not a formula
	QString error;
	std::vector<std::vector<Point>> pieces;
	std::vector<Real> breaks; // between them
};

struct Crossing
{
	int a = 0, b = 0; // the curves
	Point p;          // t: the angle on a
	Real tb = 0;      // the angle on b
};

struct Coincidence
{
	int a = 0, b = 0;
	Point from, to;
	bool whole = false;
};

struct Result
{
	Task task;
	std::vector<Curve> curves; // as in the task
	std::vector<Crossing> crossings;
	size_t crossingsFound = 0; // with those too near another one
	std::vector<Coincidence> same;
	std::vector<Point> maxima, minima;
	size_t points = 0;
	qint64 ms = 0;
	bool outOfTime = false;
	QString firstError() const;
};

Result calculate(const Task& task, const std::atomic<bool>* cancelled = nullptr);
Point pointOf(const Formula& f, Real t, bool polar, Context& c);
QString crossingName(size_t index); // A..Z, AA...

struct FitView
{
	bool ok = false;
	QString note;
	double centerX = 0, centerY = 0, halfX = 1, halfY = 1;
};
FitView fitView(const Task& task); // the view that shows the curves that are on

}
