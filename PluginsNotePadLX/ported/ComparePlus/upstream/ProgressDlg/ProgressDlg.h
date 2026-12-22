/*
 * This file is part of ComparePlus plugin for Notepad++
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <atomic>


#pragma once

// NPLX: a QProgressDialog shown by the compare itself (upstream: a Win32 window run by its own thread). The compare
// runs on the GUI thread as upstream's; after cInitialShowDelay_ms the dialog appears, application modal, and the
// progress calls let it repaint and take a click on Cancel (or Escape) every cPumpInterval_ms.

#include <cstdint>
#include <memory>
#include <string>

#include <QElapsedTimer>
#include <QString>

class QProgressDialog;
class ProgressDlg;

using progress_ptr = std::shared_ptr<ProgressDlg>;


class ProgressDlg
{
public:
	static const std::string cCancelledCause;

	static progress_ptr& Open(const wchar_t* info = NULL);

	static progress_ptr& Get()
	{
		return Inst;
	}

	static void Close()
	{
		Inst.reset();
	}

	~ProgressDlg();

	void SetInfo(const wchar_t *info);

	void Show();

	bool IsCancelled() const;
	void ThrowIfCancelled() const;

	unsigned NextPhase();
	void SetMaxCount(intptr_t max, unsigned phase = 0);
	void SetCount(intptr_t cnt, unsigned phase = 0);
	void Advance(intptr_t cnt = 1, unsigned phase = 0);

private:
	static const int cInitialShowDelay_ms = 500;
	static const int cPumpInterval_ms = 50;
	static const int cPhases[];

	static progress_ptr Inst;

	ProgressDlg();

	ProgressDlg(const ProgressDlg&) = delete;
	const ProgressDlg& operator=(const ProgressDlg&) = delete;

	void setPos(intptr_t pos);
	void update();
	// shows the dialog when it is time and lets it take events
	void pump() const;

	mutable QProgressDialog*	_dlg {nullptr};
	QString						_info;
	QElapsedTimer				_clock;
	mutable qint64				_lastPump {0};
	mutable std::atomic<bool>	_cancelled {false};

	unsigned	_phase;
	unsigned	_phaseRange;
	unsigned	_phasePosOffset;
	intptr_t	_max;
	intptr_t	_count;
	unsigned	_pos;
};
