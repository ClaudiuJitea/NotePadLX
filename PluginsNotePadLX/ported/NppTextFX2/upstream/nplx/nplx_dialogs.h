// This file is part of the NotePadLX port of NppTextFX2 (GPL-3.0).
// NPLX: the Qt dialogs that stand in for TextFX's dialog templates (CreateDialogParamA in nplx_win32.cpp).
#pragma once

#include <functional>

#include "nplx_win32.h"

class QDialog;
class QWidget;

namespace nplx
{

// makes the dialog under parent, calls attach(dialog) at once, then gives each control its ID with setDialogItem
// and sends the dialog procedure its messages with callDialog
using DialogBuilder = std::function<QDialog*(QWidget* parent, const std::function<void(QDialog*)>& attach)>;
void registerDialog(const char* templ, DialogBuilder builder);
// isControl: a QWidget of the dialog (buttons, combo boxes, edits, labels); false for a Scintilla handle
void setDialogItem(HWND dlg, int id, void* item, bool isControl);
LRESULT callDialog(HWND dlg, UINT msg, WPARAM w, LPARAM l);

} // namespace nplx
