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

// NPLX: see ProgressDlg.h.

#include "ProgressDlg.h"

#include <stdexcept>

#include <QApplication>
#include <QProgressDialog>
#include <QThread>

#include "Strings.h"


const std::string ProgressDlg::cCancelledCause	= "OpCancelled";


// Different compare phases progress end positions
const int ProgressDlg::cPhases[] = {
	5,		// Docs1 hashes
	10,		// Docs2 hashes
	20,		// Docs diff
	90,		// Blocks diff
	100,	// Results colorization and presentation
};


progress_ptr ProgressDlg::Inst;


progress_ptr& ProgressDlg::Open(const wchar_t* info)
{
	if (Inst)
		return Inst;

	Inst.reset(new ProgressDlg);

	if (info)
		Inst->SetInfo(info);

	return Inst;
}


ProgressDlg::ProgressDlg() :
		_phase(0), _phaseRange(cPhases[0]), _phasePosOffset(0), _max(cPhases[0]), _count(0), _pos(0)
{
	_clock.start();
}


ProgressDlg::~ProgressDlg()
{
	delete _dlg;
}


void ProgressDlg::SetInfo(const wchar_t *info)
{
	_info = QString::fromWCharArray(info ? info : L"");

	if (_dlg)
		_dlg->setLabelText(_info);
}


void ProgressDlg::Show()
{
	if (_dlg || _phase + 1 == std::size(cPhases))
		return;

	_dlg = new QProgressDialog(_info, QString::fromStdWString(Strings::get()["IDCANCEL"]), 0,
			cPhases[std::size(cPhases) - 1], QApplication::activeWindow());
	_dlg->setObjectName(QStringLiteral("ComparePlusProgress"));
	_dlg->setWindowTitle(QStringLiteral("ComparePlus"));
	_dlg->setWindowModality(Qt::ApplicationModal);
	_dlg->setAutoClose(false);
	_dlg->setAutoReset(false);
	_dlg->setMinimumDuration(0);
	_dlg->setValue(static_cast<int>(_pos));
	QObject::connect(_dlg, &QProgressDialog::canceled, [this] { _cancelled = true; });
	_dlg->show();
}


bool ProgressDlg::IsCancelled() const
{
	pump();

	return _cancelled;
}


void ProgressDlg::ThrowIfCancelled() const
{
	if (IsCancelled())
		throw std::runtime_error(ProgressDlg::cCancelledCause);
}


void ProgressDlg::pump() const
{
	// the swapped diff runs in a second thread (MULTITHREAD): only the GUI thread shows the dialog
	if (QThread::currentThread() != qApp->thread())
		return;

	const qint64 now = _clock.elapsed();

	if (now - _lastPump < cPumpInterval_ms)
		return;

	_lastPump = now;

	if (!_dlg)
	{
		if (now < cInitialShowDelay_ms)
			return;

		const_cast<ProgressDlg*>(this)->Show();

		if (!_dlg)
			return;
	}

	QApplication::processEvents();
}


unsigned ProgressDlg::NextPhase()
{
	ThrowIfCancelled();

	if (_phase + 1 < std::size(cPhases))
	{
		_phasePosOffset = cPhases[_phase++];
		_phaseRange = cPhases[_phase] - _phasePosOffset;
		_max = _phaseRange;
		_count = 0;
		setPos(_phasePosOffset);
	}
	else
	{
		setPos(cPhases[std::size(cPhases) - 1]);
	}

	return _phase + 1;
}


void ProgressDlg::SetMaxCount(intptr_t max, unsigned phase)
{
	ThrowIfCancelled();

	if (phase == 0 || phase - 1 == _phase)
	{
		_max = max;
		_count = 0;
	}
}


void ProgressDlg::SetCount(intptr_t cnt, unsigned phase)
{
	ThrowIfCancelled();

	if ((phase == 0 || phase - 1 == _phase) && _count < cnt && cnt <= _max)
	{
		_count = cnt;
		update();
	}
}


void ProgressDlg::Advance(intptr_t cnt, unsigned phase)
{
	ThrowIfCancelled();

	if (phase == 0 || phase - 1 == _phase)
	{
		_count += cnt;
		update();
	}
}


void ProgressDlg::setPos(intptr_t pos)
{
	_pos = static_cast<unsigned>(pos);

	if (_dlg)
		_dlg->setValue(static_cast<int>(pos));
}


void ProgressDlg::update()
{
	if (_max <= 0)
		return;

	const unsigned newPos = static_cast<unsigned>(((_count * _phaseRange) / _max) + _phasePosOffset);

	if (newPos > _pos)
		setPos(newPos);
}
