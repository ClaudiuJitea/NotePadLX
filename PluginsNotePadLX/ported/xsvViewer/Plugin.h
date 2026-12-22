// The plugin as the rest of the UI sees it (upstream src/plugin/Plugin.h, without Win32).
#pragma once

#include <QString>

#include <string>

#include "Export.h"
#include "Options.h"

class Document;
class QWidget;

namespace plugin {

xsv::Options& options();
const xsv::Palette& palette();
bool darkMode();
void optionsChanged();  // options() was modified: repaint everything, keep it for next time
void saveOptions();
void toggleTable();
void showCellInText(Document& document, size_t row, size_t column);
void exportView(Document& document, xsv::ExportFormat format);
void resetLayout();
void activateViewOf(QWidget* grid);  // the view holding this grid becomes the active view

void showOptionsDialog(QWidget* owner);
void showColumnsDialog(Document& document, QWidget* owner);
bool promptNumber(QWidget* owner, const QString& label, int& value);

}  // namespace plugin
