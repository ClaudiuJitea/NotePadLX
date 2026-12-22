// NPLX: ::SendMessage of nmf_win.h, through the NotePadLX host. MIT.

#include "nmf_win.h"

#include "NplxPluginKit.h"

LRESULT SendMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (!window)
		return 0;
	if (window == nplx::host().data()._nppHandle)
		return nplx::host().npp(message, wParam, lParam);
	return nplx::host().sciOn(window, message, wParam, lParam);
}
