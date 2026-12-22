// pycalc-plugin for Notepad++ (https://github.com/pycalc-plugin/notepad-plus-plus). Apache License 2.0 (LICENSE).
//
// NPLX: pycalc 1.0.0, ported to NotePadLX (Linux). Upstream embeds CPython 3.8 in the plugin; here the same
// interactive console (code.InteractiveConsole, input() answering "", the line protocol "0" one line / "1" a
// selection) runs in a python3 process the plugin keeps, so the system's Python is used and the editor never waits for
// it. As upstream: with "enabled" on (the default, kept for the session), pressing Enter after a line runs it and its
// output is inserted at the caret; "selected" runs the selection as a block; errors show for 7 s in a small window at
// the bottom right of the screen; code running for more than 30 s may be stopped (the console then restarts).

#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QFontDatabase>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <deque>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	enum Cmd { CMD_ENABLED, CMD_SELECTED, NP_FUNC };
	FuncItem func_item[NP_FUNC];
	bool pycalc_enabled = true;
	constexpr int heartbeatSeconds = 30;

	// the console (upstream worker.cpp's script, with a JSON line per request and per answer)
	const char driver[] = R"PY(
import code, io, json, sys, builtins
from contextlib import redirect_stdout, redirect_stderr
proto_in, proto_out = sys.stdin, sys.stdout
sys.stdin = io.StringIO("")
builtins.input = lambda *x: ""
def __help__():
    print("Welcome to Python's help utility!\nIf this is your first time using Python, you should definitely check out\n"
          "the tutorial on the internet at https://docs.python.org/3/tutorial/.")
builtins.help = __help__
repl = code.InteractiveConsole()
for raw in proto_in:
    req = json.loads(raw)
    line = req["c"].rstrip("\r\n")
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        try:
            if req["m"]:
                repl.resetbuffer()
                repl.runcode(line)
            else:
                repl.push(line)
        except BaseException as e:
            sys.stderr.write(repr(e))
    buf = out.getvalue()
    if buf == f"{line.strip()}\n":
        buf = ""
    proto_out.write(json.dumps({"out": buf, "err": err.getvalue()}) + "\n")
    proto_out.flush()
)PY";

	QPointer<QProcess> g_python;
	QByteArray g_pending; // answers not complete yet
	int g_running = 0; // requests sent, not answered
	QTimer* g_heartbeat = nullptr;

	void startPython();

	void showError(const QString& text)
	{
		auto* toast = new QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint);
		toast->setObjectName(QStringLiteral("pycalcError"));
		toast->setAttribute(Qt::WA_DeleteOnClose);
		toast->setAttribute(Qt::WA_ShowWithoutActivating);
		auto* layout = new QVBoxLayout(toast);
		auto* edit = new QPlainTextEdit(text, toast);
		edit->setObjectName(QStringLiteral("text"));
		edit->setReadOnly(true);
		edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		layout->addWidget(edit);
		toast->resize(420, 160);
		if (const QScreen* screen = QGuiApplication::primaryScreen())
		{
			const QRect r = screen->availableGeometry();
			toast->move(r.right() - toast->width(), r.bottom() - toast->height());
		}
		toast->show();
		QTimer::singleShot(7000, toast, &QWidget::close);
	}

	void insertOutput(std::string value)
	{
		if (value.empty())
			return;
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETEOLMODE) == SC_EOL_CRLF)
		{
			std::string crlf;
			for (char c : value)
				crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
			value = crlf;
		}
		h.sci(SCI_ADDTEXT, value.size(), reinterpret_cast<LPARAM>(value.data()));
	}

	void readAnswers()
	{
		g_pending += g_python->readAllStandardOutput();
		qsizetype nl;
		while ((nl = g_pending.indexOf('\n')) >= 0)
		{
			const QJsonObject answer = QJsonDocument::fromJson(g_pending.left(nl)).object();
			g_pending.remove(0, nl + 1);
			if (g_running > 0)
				g_running--;
			insertOutput(answer.value(QStringLiteral("out")).toString().toStdString());
			const QString err = answer.value(QStringLiteral("err")).toString();
			if (!err.isEmpty())
				showError(err);
		}
		if (g_running == 0)
			g_heartbeat->stop();
	}

	void stopPython()
	{
		if (!g_python)
			return;
		QProcess* p = g_python;
		g_python = nullptr;
		p->disconnect();
		p->kill();
		p->waitForFinished(1000);
		delete p;
		g_pending.clear();
		g_running = 0;
		if (g_heartbeat)
			g_heartbeat->stop();
	}

	void startPython()
	{
		if (g_python)
			return;
		if (!g_heartbeat)
		{
			// when the application goes, the console goes first (this child of the application is deleted before the
			// process is)
			struct Guard : QObject
			{
				Guard() : QObject(qApp) {}
				~Guard() override { stopPython(); }
			};
			new Guard;
			QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, stopPython);
			g_heartbeat = new QTimer(qApp);
			g_heartbeat->setInterval(heartbeatSeconds * 1000);
			QObject::connect(g_heartbeat, &QTimer::timeout, g_heartbeat, [] {
				if (g_running > 0 && nplx::askYesNo("Warning", "The Python code has been running for a long time. Do you want to terminate it?"))
				{
					stopPython();
					startPython();
				}
			});
		}
		QString python = QStandardPaths::findExecutable(QStringLiteral("python3"));
		if (python.isEmpty())
			python = QStandardPaths::findExecutable(QStringLiteral("python"));
		if (python.isEmpty())
		{
			showError(QStringLiteral("pycalc: Python 3 was not found (python3 on the PATH)."));
			return;
		}
		auto* p = new QProcess(qApp);
		g_python = p;
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
		env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
		p->setProcessEnvironment(env);
		QObject::connect(p, &QProcess::readyReadStandardOutput, p, readAnswers);
		QObject::connect(p, &QProcess::finished, p, [p] {
			if (g_python == p) // ended by itself (exit() in the code, for example): a new one at the next line
			{
				g_python = nullptr;
				g_running = 0;
				g_pending.clear();
				p->deleteLater();
			}
		});
		p->start(python, { QStringLiteral("-u"), QStringLiteral("-c"), QString::fromLatin1(driver) });
	}

	void execute_python_code(const std::string& code, bool multiline)
	{
		startPython();
		if (!g_python)
			return;
		const QJsonObject req{ { QStringLiteral("m"), multiline ? 1 : 0 }, { QStringLiteral("c"), QString::fromStdString(code) } };
		g_python->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
		if (g_running++ == 0)
			g_heartbeat->start();
	}

	std::string get_eol()
	{
		const LRESULT mode = nplx::host().sci(SCI_GETEOLMODE);
		return mode == SC_EOL_CRLF ? "\r\n" : mode == SC_EOL_CR ? "\r" : "\n";
	}

	void calc_selected()
	{
		const nplx::Host& h = nplx::host();
		std::string code = h.selectedText();
		if (code.empty())
			return;
		h.sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(h.sci(SCI_GETSELECTIONEND)));
		if (code.back() != '\n' && code.back() != '\r')
		{
			const std::string eol = get_eol();
			h.sci(SCI_ADDTEXT, eol.size(), reinterpret_cast<LPARAM>(eol.data()));
		}
		execute_python_code(code, true);
	}

	bool is_press_enter(int ch)
	{
		const LRESULT mode = nplx::host().sci(SCI_GETEOLMODE);
		return (ch == '\r' && (mode == SC_EOL_CRLF || mode == SC_EOL_CR)) || (ch == '\n' && mode == SC_EOL_LF);
	}

	void on_key_press(const SCNotification* scn)
	{
		if (!pycalc_enabled || !is_press_enter(scn->ch))
			return;
		const nplx::Host& h = nplx::host();
		const Sci_Position line = h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(h.sci(SCI_GETCURRENTPOS))) - 1;
		if (line < 0)
			return;
		const std::string code = h.textRange(h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)));
		execute_python_code(code + "\n", false);
	}

	void enabled_toggle()
	{
		pycalc_enabled = !pycalc_enabled;
		nplx::host().setMenuCheck(func_item[CMD_ENABLED], pycalc_enabled);
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(func_item[CMD_ENABLED], "enabled");
			func_item[CMD_ENABLED]._pFunc = enabled_toggle;
			func_item[CMD_ENABLED]._init2Check = pycalc_enabled;
			nplx::setItemName(func_item[CMD_SELECTED], "selected");
			func_item[CMD_SELECTED]._pFunc = calc_selected;
		}
	} init;

	void notify(SCNotification* scn)
	{
		switch (scn->nmhdr.code)
		{
			case SCN_CHARADDED:
				if (scn->nmhdr.hwndFrom == nplx::host().currentView())
					on_key_press(scn);
				break;
			case NPPN_SHUTDOWN:
				stopPython();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("pycalc", func_item, NP_FUNC, notify, message)
