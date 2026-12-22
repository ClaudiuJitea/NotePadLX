// NotePadLX rewrite of the DBGp plugin 0.14.2.1 by Damjan Zobo Cvetko and Robert Di Pardo (Delphi/Free Pascal, GNU GPL v3).
//
// A debugger client for the DBGp protocol (Xdebug for PHP, and the other DBGp engines): it listens for the engine's
// connection (port 9003), shows where the script stopped, and steps into, over and out, runs, runs to the caret and
// stops; line, conditional and exception breakpoints (toggled in the editor, listed and edited in a tab); the stack;
// the local and global variables, their children fetched as they are opened; watches evaluated at each stop; eval;
// raw DBGp commands; remote to local path maps, or the remote source fetched with the source command.
//
// NPLX: a rewrite in Qt of upstream's DbgpWinSocket, dbgpnppplugin and its forms; one docked window with tabs in
// place of upstream's separate docked forms; one debugging session at a time (a second connection waits until the
// first ends); the settings in dbgp.ini ([Misc], [Features], [Mapping] MapN=ip;idekey;remote;local, as upstream). Not
// taken over: the variable popups on mouse hover.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <functional>
#include <memory>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
enum Cmd {
	CMD_DEBUGGER, CMD_SEP1, CMD_STEP_INTO, CMD_STEP_OVER, CMD_STEP_OUT, CMD_RUN_TO, CMD_RUN, CMD_STOP, CMD_SEP2, CMD_EVAL,
	CMD_BREAKPOINT, CMD_SEP3, CMD_LOCAL, CMD_GLOBAL, CMD_STACK, CMD_BREAKPOINTS, CMD_WATCHES, CMD_SEP4, CMD_CONFIG, CMD_SEP5,
	CMD_ABOUT, CMD_COUNT
};
FuncItem g_funcs[CMD_COUNT];
ShortcutKey g_keyStepInto{ false, false, false, 0x76 };  // F7
ShortcutKey g_keyStepOver{ false, false, false, 0x77 };  // F8
ShortcutKey g_keyStepOut{ false, false, true, 0x77 };    // Shift+F8
ShortcutKey g_keyRun{ false, false, true, 0x78 };        // Shift+F9 (upstream: "F9" with shift set)
ShortcutKey g_keyEval{ true, false, false, 0x76 };       // Ctrl+F7
ShortcutKey g_keyBreakpoint{ true, false, false, 0x78 }; // Ctrl+F9

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s("dbgp");
	return s;
}

bool flag(const char* section, const char* k, bool def)
{
	const std::string v = ini().get(section, k);
	return v.empty() ? def : v == "1";
}

struct Map
{
	QString ip, idekey, remote, local;
};

QList<Map> maps()
{
	QList<Map> out;
	for (int i = 0; i < 100; ++i)
	{
		const QString v = QString::fromStdString(ini().get("Mapping", "Map" + std::to_string(i)));
		if (v.isEmpty())
			continue;
		const QStringList parts = v.split(QLatin1Char(';'));
		if (parts.size() >= 4)
			out << Map{ parts[0], parts[1], parts[2], parts[3] };
	}
	return out;
}

int g_markerBreak = 22;
int g_markerArrow = 23;

void defineMarkers(NppHandle view)
{
	if (!view)
		return;
	host().sciOn(view, SCI_MARKERDEFINE, g_markerBreak, SC_MARK_CIRCLE);
	host().sciOn(view, SCI_MARKERSETFORE, g_markerBreak, 0x000080);
	host().sciOn(view, SCI_MARKERSETBACK, g_markerBreak, 0x2020E0);
	host().sciOn(view, SCI_MARKERDEFINE, g_markerArrow, SC_MARK_SHORTARROW);
	host().sciOn(view, SCI_MARKERSETFORE, g_markerArrow, 0x004000);
	host().sciOn(view, SCI_MARKERSETBACK, g_markerArrow, 0x30C030);
	const auto mask = host().sciOn(view, SCI_GETMARGINMASKN, 1);
	host().sciOn(view, SCI_SETMARGINMASKN, 1, mask | (1 << g_markerBreak) | (1 << g_markerArrow));
}

QString decode(const QString& text, const QString& encoding)
{
	return encoding == QLatin1String("base64") ? QString::fromUtf8(QByteArray::fromBase64(text.trimmed().toLatin1())) : text;
}

// ---------------------------------------------------------------------------------------------------------------
// the protocol's XML: a light DOM

struct Node
{
	QString name;
	QMap<QString, QString> attributes;
	QString text;
	QList<std::shared_ptr<Node>> children;
	QString attr(const char* k) const { return attributes.value(QLatin1String(k)); }
	std::shared_ptr<Node> child(const char* n) const
	{
		for (const auto& c : children)
			if (c->name == QLatin1String(n))
				return c;
		return nullptr;
	}
	QString value() const { return decode(text, attr("encoding")); }
};
using NodeP = std::shared_ptr<Node>;

NodeP parseXml(const QByteArray& data)
{
	QXmlStreamReader xml(data);
	QList<NodeP> stack;
	NodeP root;
	while (!xml.atEnd())
	{
		xml.readNext();
		if (xml.isStartElement())
		{
			auto n = std::make_shared<Node>();
			n->name = xml.name().toString();
			for (const auto& a : xml.attributes())
				n->attributes.insert(a.name().toString(), a.value().toString());
			if (stack.isEmpty())
				root = n;
			else
				stack.back()->children << n;
			stack << n;
		}
		else if (xml.isCharacters() && !stack.isEmpty())
			stack.back()->text += xml.text().toString();
		else if (xml.isEndElement() && !stack.isEmpty())
			stack.removeLast();
	}
	return root;
}

// ---------------------------------------------------------------------------------------------------------------
// breakpoints

struct Breakpoint
{
	QString type = QStringLiteral("line"); // line, conditional, exception
	QString file;                          // local path
	int line = 0;
	QString expression;                    // conditional: the condition; exception: its name
	QString id;                            // the engine's id in the session
	bool enabled = true;
	int markerHandle = -1;
};

QList<Breakpoint> g_breakpoints;

// ---------------------------------------------------------------------------------------------------------------
// a session

class Panel;
QPointer<Panel> g_panel;

class Session : public QObject
{
public:
	QTcpSocket* socket;
	QByteArray buffer;
	int nextId = 1;
	QMap<int, std::function<void(const NodeP&)>> pending;
	QString state = QStringLiteral("starting");
	QString ip, idekey, appid, language, fileUri;
	QMap<QString, QString> sourceFiles; // remote uri -> local temp copy
	std::function<void(const QString&, bool)> log;

	explicit Session(QTcpSocket* s) : socket(s)
	{
		socket->setParent(this);
		ip = socket->peerAddress().toString();
		if (ip.startsWith(QLatin1String("::ffff:")))
			ip = ip.mid(7);
		if (ip == QLatin1String("::1"))
			ip = QStringLiteral("127.0.0.1");
	}

	// DBGp: "command -i id args -- base64(data)\0"
	void send(const QString& command, const QString& args = QString(), const QByteArray& data = QByteArray(), std::function<void(const NodeP&)> done = nullptr)
	{
		const int id = nextId++;
		QString line = command + QStringLiteral(" -i %1").arg(id);
		if (!args.isEmpty())
			line += QLatin1Char(' ') + args;
		if (!data.isNull())
			line += QStringLiteral(" -- ") + QString::fromLatin1(data.toBase64());
		if (done)
			pending.insert(id, done);
		if (log)
			log(line, true);
		socket->write(line.toUtf8() + '\0');
		socket->flush();
	}

	// "length\0xml\0"
	QList<NodeP> read()
	{
		QList<NodeP> out;
		buffer += socket->readAll();
		for (;;)
		{
			const qsizetype nul = buffer.indexOf('\0');
			if (nul < 0)
				break;
			bool ok = false;
			const qsizetype length = buffer.left(nul).toLongLong(&ok);
			if (!ok)
			{
				buffer.clear();
				break;
			}
			if (buffer.size() < nul + 1 + length + 1)
				break;
			const QByteArray xml = buffer.mid(nul + 1, length);
			buffer.remove(0, nul + 1 + length + 1);
			if (log)
				log(QString::fromUtf8(xml), false);
			if (NodeP n = parseXml(xml))
				out << n;
		}
		return out;
	}

	static QString uriToFile(const QString& uri)
	{
		if (uri.startsWith(QLatin1String("file://")))
			return QUrl(uri).toLocalFile();
		return QString();
	}

	// upstream MapRemoteToLocal
	QString remoteToLocal(const QString& remote)
	{
		const QString source = QUrl::fromPercentEncoding(remote.toUtf8());
		const QString file = uriToFile(remote);
		if (flag("Misc", "local_setup", true) && !source.startsWith(QLatin1String("dbgp:")))
			return file.isEmpty() ? sourceToLocal(remote) : file;
		if (source.startsWith(QLatin1String("dbgp:")) || flag("Misc", "use_source", false))
			return sourceToLocal(remote);
		for (const Map& m : maps())
		{
			if ((!m.ip.isEmpty() && m.ip != ip) || (!m.idekey.isEmpty() && m.idekey != idekey))
				continue;
			if (source.startsWith(m.remote, Qt::CaseInsensitive))
			{
				if (m.local.compare(QLatin1String("DBGP:"), Qt::CaseInsensitive) == 0)
					return sourceToLocal(remote);
				return QDir::cleanPath(m.local + QLatin1Char('/') + source.mid(m.remote.size()));
			}
		}
		if (!file.isEmpty() && QFileInfo::exists(file))
			return file;
		return sourceToLocal(remote);
	}

	// upstream MapLocalToRemote
	QString localToRemote(const QString& local)
	{
		for (auto it = sourceFiles.begin(); it != sourceFiles.end(); ++it)
			if (it.value() == local)
				return it.key();
		if (flag("Misc", "local_setup", true))
			return QUrl::fromLocalFile(local).toString(QUrl::FullyEncoded);
		for (const Map& m : maps())
		{
			if ((!m.ip.isEmpty() && m.ip != ip) || (!m.idekey.isEmpty() && m.idekey != idekey))
				continue;
			if (!m.local.isEmpty() && local.startsWith(m.local))
			{
				QString rest = local.mid(m.local.size());
				if (m.remote.endsWith(QLatin1Char('/')) && rest.startsWith(QLatin1Char('/')))
					rest.remove(0, 1);
				return m.remote + rest;
			}
		}
		if (ip == QLatin1String("127.0.0.1"))
			return QUrl::fromLocalFile(local).toString(QUrl::FullyEncoded);
		return QString();
	}

	// upstream MapSourceToLocal: the source fetched (synchronously, as upstream) and kept in a temporary file
	QString sourceToLocal(const QString& remote)
	{
		if (sourceFiles.contains(remote))
			return sourceFiles.value(remote);
		const QString dir = QDir::tempPath() + QStringLiteral("/nplx-dbgp");
		QDir().mkpath(dir);
		QString name = QUrl(remote).fileName();
		if (name.isEmpty())
			name = QStringLiteral("source");
		const QString path = dir + QStringLiteral("/%1_%2").arg(sourceFiles.size()).arg(name);
		bool done = false;
		QString text;
		send(QStringLiteral("source"), QStringLiteral("-f %1").arg(remote), QByteArray(), [&](const NodeP& n) {
			text = n->value();
			done = true;
		});
		for (int i = 0; i < 500 && !done && socket->state() == QAbstractSocket::ConnectedState; ++i)
		{
			if (socket->waitForReadyRead(10))
				dispatch(read());
		}
		QFile f(path);
		if (f.open(QIODevice::WriteOnly))
			f.write(text.toUtf8());
		sourceFiles.insert(remote, path);
		return path;
	}

	std::function<void(const NodeP&)> onAsync; // a response without a callback (the run commands' answers)

	void dispatch(const QList<NodeP>& nodes)
	{
		for (const NodeP& n : nodes)
		{
			if (n->attr("status").size())
				state = n->attr("status");
			const int id = n->attr("transaction_id").toInt();
			auto it = pending.find(id);
			if (it != pending.end())
			{
				auto fn = it.value();
				pending.erase(it);
				fn(n);
			}
			else if (onAsync)
				onAsync(n);
		}
	}
};

// ---------------------------------------------------------------------------------------------------------------
// the window

class Panel : public QWidget
{
public:
	QTcpServer server;
	QPointer<Session> session;
	QList<QPointer<QTcpSocket>> waiting;
	QLabel* status;
	QTabWidget* tabs;
	QTreeWidget *local, *global, *stack, *watches, *evalTree;
	QTableWidget* breakpoints;
	QPlainTextEdit* raw;
	QStringList watchList;
	QString currentFile;
	int currentLine = 0;
	int stackDepth = 0;
	bool visible = false;

	Panel()
	{
		setObjectName(QStringLiteral("DBGpPanel"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* bar = new QHBoxLayout;
		auto button = [this, bar](const QString& text, const char* name, std::function<void()> fn) {
			auto* b = new QToolButton(this);
			b->setText(text);
			b->setObjectName(QLatin1String(name));
			b->setAutoRaise(true);
			connect(b, &QToolButton::clicked, this, fn);
			bar->addWidget(b);
		};
		button(QStringLiteral("Run"), "run", [this] { resume(QStringLiteral("run")); });
		button(QStringLiteral("Into"), "stepInto", [this] { resume(QStringLiteral("step_into")); });
		button(QStringLiteral("Over"), "stepOver", [this] { resume(QStringLiteral("step_over")); });
		button(QStringLiteral("Out"), "stepOut", [this] { resume(QStringLiteral("step_out")); });
		button(QStringLiteral("To caret"), "runTo", [this] { runToCaret(); });
		button(QStringLiteral("Stop"), "stop", [this] { stopSession(); });
		button(QStringLiteral("Detach"), "detach", [this] { detach(); });
		button(QStringLiteral("Breakpoint"), "breakpoint", [this] { toggleBreakpointAtCaret(); });
		button(QStringLiteral("Eval"), "eval", [this] { evalPrompt(); });
		button(QStringLiteral("Raw"), "raw", [this] { rawPrompt(); });
		bar->addStretch(1);
		layout->addLayout(bar);
		status = new QLabel(this);
		status->setObjectName(QStringLiteral("status"));
		layout->addWidget(status);
		tabs = new QTabWidget(this);
		layout->addWidget(tabs, 1);
		auto tree = [this](const QString& title, const QStringList& headers, const char* name) {
			auto* t = new QTreeWidget(this);
			t->setObjectName(QLatin1String(name));
			t->setHeaderLabels(headers);
			t->header()->setSectionResizeMode(QHeaderView::Interactive);
			tabs->addTab(t, title);
			return t;
		};
		local = tree(QStringLiteral("Local Context"), { QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Value") }, "local");
		global = tree(QStringLiteral("Global Context"), { QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Value") }, "global");
		stack = tree(QStringLiteral("Stack"), { QStringLiteral("Level"), QStringLiteral("Where"), QStringLiteral("File"), QStringLiteral("Line") }, "stack");
		breakpoints = new QTableWidget(0, 4, this);
		breakpoints->setObjectName(QStringLiteral("breakpoints"));
		breakpoints->setHorizontalHeaderLabels({ QStringLiteral("Type"), QStringLiteral("File"), QStringLiteral("Line"), QStringLiteral("Expression") });
		breakpoints->horizontalHeader()->setStretchLastSection(true);
		breakpoints->setSelectionBehavior(QAbstractItemView::SelectRows);
		breakpoints->setEditTriggers(QAbstractItemView::NoEditTriggers);
		breakpoints->setContextMenuPolicy(Qt::ActionsContextMenu);
		auto* bpPage = new QWidget;
		auto* bpLayout = new QVBoxLayout(bpPage);
		bpLayout->setContentsMargins(0, 0, 0, 0);
		bpLayout->addWidget(breakpoints, 1);
		auto* bpButtons = new QHBoxLayout;
		auto* bpAdd = new QPushButton(QStringLiteral("Add..."), bpPage);
		bpAdd->setObjectName(QStringLiteral("bpAdd"));
		auto* bpEdit = new QPushButton(QStringLiteral("Edit..."), bpPage);
		auto* bpDelete = new QPushButton(QStringLiteral("Delete"), bpPage);
		bpDelete->setObjectName(QStringLiteral("bpDelete"));
		auto* bpRefresh = new QPushButton(QStringLiteral("Refresh"), bpPage);
		for (auto* b : { bpAdd, bpEdit, bpDelete, bpRefresh })
			bpButtons->addWidget(b);
		bpButtons->addStretch(1);
		bpLayout->addLayout(bpButtons);
		tabs->addTab(bpPage, QStringLiteral("Breakpoints"));
		watches = tree(QStringLiteral("Watches"), { QStringLiteral("Expression"), QStringLiteral("Type"), QStringLiteral("Value") }, "watches");
		watches->setContextMenuPolicy(Qt::ActionsContextMenu);
		auto* addWatch = new QAction(QStringLiteral("Add watch..."), watches);
		auto* removeWatch = new QAction(QStringLiteral("Remove watch"), watches);
		watches->addAction(addWatch);
		watches->addAction(removeWatch);
		evalTree = tree(QStringLiteral("Eval"), { QStringLiteral("Expression"), QStringLiteral("Type"), QStringLiteral("Value") }, "evalResult");
		raw = new QPlainTextEdit(this);
		raw->setObjectName(QStringLiteral("rawLog"));
		raw->setReadOnly(true);
		raw->setMaximumBlockCount(5000);
		tabs->addTab(raw, QStringLiteral("Raw"));

		for (QTreeWidget* t : { local, global, watches, evalTree })
			connect(t, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) { fetchChildren(item); });
		connect(stack, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
			const int level = item->text(0).toInt();
			gotoLine(item->data(2, Qt::UserRole).toString(), item->text(3).toInt());
			getContext(0, level, local);
		});
		connect(breakpoints, &QTableWidget::cellDoubleClicked, this, [this](int row) {
			if (row < g_breakpoints.size() && !g_breakpoints[row].file.isEmpty())
				gotoLine(g_breakpoints[row].file, g_breakpoints[row].line, false);
		});
		connect(bpAdd, &QPushButton::clicked, this, [this] { editBreakpoint(-1); });
		connect(bpEdit, &QPushButton::clicked, this, [this] { editBreakpoint(breakpoints->currentRow()); });
		connect(bpDelete, &QPushButton::clicked, this, [this] { deleteBreakpoint(breakpoints->currentRow()); });
		connect(bpRefresh, &QPushButton::clicked, this, [this] { listBreakpoints(); });
		connect(addWatch, &QAction::triggered, this, [this] {
			bool ok = false;
			const QString e = QInputDialog::getText(this, QStringLiteral("Add watch"), QStringLiteral("Expression:"), QLineEdit::Normal, host().selectedText().c_str(), &ok);
			if (ok && !e.trimmed().isEmpty())
			{
				watchList << e.trimmed();
				refreshWatches();
			}
		});
		connect(removeWatch, &QAction::triggered, this, [this] {
			if (QTreeWidgetItem* item = watches->currentItem())
			{
				while (item->parent())
					item = item->parent();
				watchList.removeAt(watches->indexOfTopLevelItem(item));
				refreshWatches();
			}
		});
		connect(&server, &QTcpServer::newConnection, this, [this] {
			while (QTcpSocket* s = server.nextPendingConnection())
			{
				waiting << s;
				connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
			}
			if (!session)
				startNext();
		});
		updateStatus();
		fillBreakpoints();
	}

	~Panel() override { endSession(false); }

	void listen()
	{
		ini().load();
		const int port = ini().getInt("Misc", "listen_port", 9003);
		if (server.isListening() && server.serverPort() == port)
			return;
		server.close();
		server.listen(QHostAddress::Any, static_cast<quint16>(port));
		updateStatus();
	}

	void updateStatus()
	{
		QString text;
		if (!server.isListening())
			text = QStringLiteral("Not listening (port %1 in use?)").arg(ini().getInt("Misc", "listen_port", 9003));
		else if (!session)
			text = QStringLiteral("Listening on port %1: waiting for a debugger engine").arg(server.serverPort());
		else
			text = QStringLiteral("%1 %2 [%3, idekey %4]: %5").arg(session->language, QFileInfo(Session::uriToFile(session->fileUri)).fileName(), session->ip, session->idekey, session->state);
		status->setText(text);
	}

	void log(const QString& text, bool out)
	{
		raw->appendPlainText((out ? QStringLiteral(">> ") : QStringLiteral("<< ")) + text);
	}

	void startNext()
	{
		while (!waiting.isEmpty() && !session)
		{
			QPointer<QTcpSocket> s = waiting.takeFirst();
			if (!s || s->state() != QAbstractSocket::ConnectedState)
				continue;
			disconnect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
			session = new Session(s);
			session->setParent(this);
			session->log = [this](const QString& t, bool out) { log(t, out); };
			session->onAsync = [this](const NodeP& n) { handle(n); };
			connect(s, &QTcpSocket::readyRead, session, [this] {
				if (session)
					session->dispatch(session->read());
			});
			connect(s, &QTcpSocket::disconnected, session, [this] { endSession(true); });
			if (s->bytesAvailable())
				session->dispatch(session->read());
		}
		updateStatus();
	}

	// the init packet and the run commands' answers
	void handle(const NodeP& n)
	{
		if (n->name == QLatin1String("init"))
		{
			session->state = QStringLiteral("starting");
			session->ip = session->ip.isEmpty() ? QStringLiteral("127.0.0.1") : session->ip;
			session->idekey = n->attr("idekey");
			session->appid = n->attr("appid");
			session->language = n->attr("language");
			session->fileUri = n->attr("fileuri");
			session->send(QStringLiteral("feature_set"), QStringLiteral("-n max_depth -v %1").arg(ini().getInt("Features", "max_depth", 3)));
			session->send(QStringLiteral("feature_set"), QStringLiteral("-n max_children -v %1").arg(ini().getInt("Features", "max_children", 15)));
			session->send(QStringLiteral("feature_set"), QStringLiteral("-n max_data -v %1").arg(ini().getInt("Features", "max_data", 512)));
			for (int i = 0; i < g_breakpoints.size(); ++i)
				setBreakpoint(i);
			if (!visible)
				setPanelVisible(true);
			resume(flag("Misc", "break_first_line", false) ? QStringLiteral("step_into") : QStringLiteral("run"));
			updateStatus();
		}
		else if (n->name == QLatin1String("response") && n->attr("status") == QLatin1String("stopped"))
			endSession(true);
		else if (n->name == QLatin1String("stream"))
			log(QStringLiteral("[%1] ").arg(n->attr("type")) + n->value(), false);
	}

	void resume(const QString& command)
	{
		if (!session || session->state == QLatin1String("stopping") || session->state == QLatin1String("stopped"))
			return;
		clearArrow();
		session->state = QStringLiteral("running");
		updateStatus();
		session->send(command, QString(), QByteArray(), [this](const NodeP& n) { afterResume(n); });
	}

	void afterResume(const NodeP& n)
	{
		updateStatus();
		const QString st = n->attr("status");
		if (st == QLatin1String("break"))
		{
			if (NodeP msg = n->child("xdebug:message"))
				if (!msg->attr("filename").isEmpty())
					gotoLine(session->remoteToLocal(msg->attr("filename")), msg->attr("lineno").toInt());
			getStack();
			getContext(0, 0, local);
			if (flag("Misc", "refresh_global", false) || global->topLevelItemCount() == 0)
				getContext(1, 0, global);
			refreshWatches();
		}
		else if (st == QLatin1String("stopping"))
			stopSession();
		else if (st == QLatin1String("stopped"))
			endSession(true);
	}

	void getStack()
	{
		session->send(QStringLiteral("stack_get"), QString(), QByteArray(), [this](const NodeP& n) {
			stack->clear();
			bool first = true;
			for (const NodeP& c : n->children)
			{
				if (c->name != QLatin1String("stack"))
					continue;
				const QString file = session ? session->remoteToLocal(c->attr("filename")) : QString();
				auto* item = new QTreeWidgetItem(stack, { c->attr("level"), c->attr("where"), QFileInfo(file).fileName(), c->attr("lineno") });
				item->setData(2, Qt::UserRole, file);
				item->setToolTip(2, file);
				if (first)
				{
					gotoLine(file, c->attr("lineno").toInt());
					first = false;
				}
			}
		});
	}

	void addProperty(QTreeWidgetItem* parent, QTreeWidget* tree, const NodeP& p, int depth, int contextId)
	{
		QString value = p->value();
		const int numChildren = p->attr("numchildren").toInt();
		const QString type = p->attr("classname").isEmpty() ? p->attr("type") : p->attr("type") + QStringLiteral(" (") + p->attr("classname") + QLatin1Char(')');
		if (p->attr("type") == QLatin1String("array") || p->attr("type") == QLatin1String("object") || p->attr("type") == QLatin1String("hash"))
			value = QStringLiteral("[%1]").arg(numChildren);
		const QStringList cols{ p->attr("name"), type, value };
		auto* item = parent ? new QTreeWidgetItem(parent, cols) : new QTreeWidgetItem(tree, cols);
		item->setData(0, Qt::UserRole, p->attr("fullname"));
		item->setData(1, Qt::UserRole, depth);
		item->setData(2, Qt::UserRole, contextId);
		item->setToolTip(2, value);
		int shown = 0;
		for (const NodeP& c : p->children)
			if (c->name == QLatin1String("property"))
			{
				addProperty(item, tree, c, depth, contextId);
				++shown;
			}
		if (numChildren > shown && shown == 0)
			item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
	}

	void getContext(int contextId, int depth, QTreeWidget* tree)
	{
		if (!session)
			return;
		session->send(QStringLiteral("context_get"), QStringLiteral("-d %1 -c %2").arg(depth).arg(contextId), QByteArray(), [=, this](const NodeP& n) {
			tree->clear();
			for (const NodeP& p : n->children)
				if (p->name == QLatin1String("property"))
					addProperty(nullptr, tree, p, depth, contextId);
		});
	}

	// an item opened whose children were not sent: property_get
	void fetchChildren(QTreeWidgetItem* item)
	{
		if (!session || item->childCount() > 0 || item->data(0, Qt::UserRole).toString().isEmpty())
			return;
		QTreeWidget* tree = item->treeWidget();
		const QString fullname = item->data(0, Qt::UserRole).toString();
		session->send(QStringLiteral("property_get"),
			QStringLiteral("-d %1 -c %2 -n %3").arg(item->data(1, Qt::UserRole).toInt()).arg(item->data(2, Qt::UserRole).toInt()).arg(quoteArg(fullname)), QByteArray(),
			[this, item = QPointer<QTreeWidget>(tree), fullname](const NodeP& n) {
				if (!item)
					return;
				QTreeWidgetItem* target = findByFullname(item, fullname);
				if (!target)
					return;
				if (NodeP p = n->child("property"))
					for (const NodeP& c : p->children)
						if (c->name == QLatin1String("property"))
							addProperty(target, item, c, target->data(1, Qt::UserRole).toInt(), target->data(2, Qt::UserRole).toInt());
				target->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
			});
	}

	static QTreeWidgetItem* findByFullname(QTreeWidget* tree, const QString& fullname)
	{
		QList<QTreeWidgetItem*> todo;
		for (int i = 0; i < tree->topLevelItemCount(); ++i)
			todo << tree->topLevelItem(i);
		while (!todo.isEmpty())
		{
			QTreeWidgetItem* i = todo.takeFirst();
			if (i->data(0, Qt::UserRole).toString() == fullname)
				return i;
			for (int c = 0; c < i->childCount(); ++c)
				todo << i->child(c);
		}
		return nullptr;
	}

	static QString quoteArg(QString s)
	{
		s.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
		return QLatin1Char('"') + s + QLatin1Char('"');
	}

	void evaluate(const QString& expression, QTreeWidget* tree, int index)
	{
		if (!session)
			return;
		session->send(QStringLiteral("eval"), QString(), expression.toUtf8(), [=, this](const NodeP& n) {
			QTreeWidgetItem* old = index < tree->topLevelItemCount() ? tree->topLevelItem(index) : nullptr;
			NodeP p = n->child("property");
			auto* item = new QTreeWidgetItem({ expression, QString(), QString() });
			if (p)
			{
				QTreeWidget scratch;
				addProperty(nullptr, &scratch, p, 0, 0);
				QTreeWidgetItem* made = scratch.takeTopLevelItem(0);
				delete item;
				item = made;
				item->setText(0, expression);
				item->setData(0, Qt::UserRole, QString()); // eval results are not fetched further
			}
			else if (NodeP e = n->child("error"))
				item->setText(2, e->child("message") ? e->child("message")->text : QStringLiteral("error"));
			if (old)
				delete old;
			tree->insertTopLevelItem(std::min(index, tree->topLevelItemCount()), item);
		});
	}

	void refreshWatches()
	{
		if (!session)
		{
			watches->clear();
			for (const QString& w : watchList)
				new QTreeWidgetItem(watches, { w });
			return;
		}
		while (watches->topLevelItemCount() > watchList.size())
			delete watches->topLevelItem(watches->topLevelItemCount() - 1);
		for (int i = 0; i < watchList.size(); ++i)
			evaluate(watchList[i], watches, i);
	}

	void evalPrompt()
	{
		if (!session)
			return;
		bool ok = false;
		const QString e = QInputDialog::getText(this, QStringLiteral("Eval"), QStringLiteral("Expression:"), QLineEdit::Normal, QString::fromStdString(host().selectedText()), &ok);
		if (!ok || e.trimmed().isEmpty())
			return;
		evalTree->clear();
		evaluate(e.trimmed(), evalTree, 0);
		tabs->setCurrentWidget(evalTree);
	}

	void rawPrompt()
	{
		if (!session)
			return;
		bool ok = false;
		const QString line = QInputDialog::getText(this, QStringLiteral("DBGp command"), QStringLiteral("Command (without -i; data after --):"), QLineEdit::Normal, QString(), &ok);
		if (!ok || line.trimmed().isEmpty())
			return;
		const qsizetype dash = line.indexOf(QStringLiteral(" -- "));
		const QString head = (dash >= 0 ? line.left(dash) : line).trimmed();
		const qsizetype space = head.indexOf(QLatin1Char(' '));
		session->send(space < 0 ? head : head.left(space), space < 0 ? QString() : head.mid(space + 1), dash >= 0 ? line.mid(dash + 4).toUtf8() : QByteArray(), [this](const NodeP&) {});
		tabs->setCurrentWidget(raw);
	}

	void runToCaret()
	{
		if (!session)
			return;
		const QString file = QString::fromStdString(host().currentPath());
		const int line = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))) + 1;
		const QString remote = session->localToRemote(file);
		if (remote.isEmpty())
			return;
		session->send(QStringLiteral("breakpoint_set"), QStringLiteral("-t line -r 1 -f %1 -n %2").arg(remote).arg(line));
		resume(QStringLiteral("run"));
	}

	void stopSession()
	{
		if (session)
			session->send(QStringLiteral("stop"), QString(), QByteArray(), [this](const NodeP&) { endSession(true); });
	}

	void detach()
	{
		if (session)
			session->send(QStringLiteral("detach"), QString(), QByteArray(), [this](const NodeP&) { endSession(true); });
	}

	void endSession(bool next)
	{
		if (!session)
			return;
		Session* s = session;
		session = nullptr;
		s->onAsync = nullptr;
		s->socket->disconnect(this);
		s->socket->disconnectFromHost();
		s->deleteLater();
		for (Breakpoint& b : g_breakpoints)
			b.id.clear();
		clearArrow();
		local->clear();
		global->clear();
		stack->clear();
		refreshWatches();
		if (next)
		{
			updateStatus();
			startNext();
		}
	}

	// ---- the editor

	void clearArrow()
	{
		for (NppHandle v : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
			if (v)
				host().sciOn(v, SCI_MARKERDELETEALL, g_markerArrow);
	}

	void gotoLine(const QString& file, int line, bool arrow = true)
	{
		if (file.isEmpty())
			return;
		const std::wstring w = nplx::widen(file.toStdString());
		if (QString::fromStdString(host().currentPath()) != file && !host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
		if (QString::fromStdString(host().currentPath()) != file)
			return;
		defineMarkers(host().currentView());
		if (arrow)
		{
			clearArrow();
			host().sci(SCI_MARKERADD, static_cast<WPARAM>(line - 1), g_markerArrow);
			currentFile = file;
			currentLine = line;
		}
		host().sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(line - 1));
		host().sci(SCI_GOTOLINE, static_cast<WPARAM>(line - 1));
		redrawBreakpointMarkers();
	}

	void redrawBreakpointMarkers()
	{
		const QString file = QString::fromStdString(host().currentPath());
		defineMarkers(host().currentView());
		host().sci(SCI_MARKERDELETEALL, static_cast<WPARAM>(g_markerBreak));
		for (Breakpoint& b : g_breakpoints)
			if (b.file == file && b.type != QLatin1String("exception"))
				b.markerHandle = static_cast<int>(host().sci(SCI_MARKERADD, static_cast<WPARAM>(b.line - 1), g_markerBreak));
	}

	// the breakpoints' lines followed as the text is edited
	void syncBreakpointLines()
	{
		const QString file = QString::fromStdString(host().currentPath());
		for (Breakpoint& b : g_breakpoints)
			if (b.file == file && b.markerHandle >= 0)
			{
				const auto line = host().sci(SCI_MARKERLINEFROMHANDLE, static_cast<WPARAM>(b.markerHandle));
				if (line >= 0)
					b.line = static_cast<int>(line) + 1;
			}
	}

	void setBreakpoint(int i)
	{
		if (!session || i < 0 || i >= g_breakpoints.size())
			return;
		Breakpoint& b = g_breakpoints[i];
		QString args;
		QByteArray data;
		if (b.type == QLatin1String("exception"))
			args = QStringLiteral("-t exception -x %1").arg(b.expression);
		else
		{
			const QString remote = session->localToRemote(b.file);
			if (remote.isEmpty())
				return;
			args = QStringLiteral("-t %1 -f %2 -n %3").arg(b.type, remote).arg(b.line);
			if (b.type == QLatin1String("conditional"))
				data = b.expression.toUtf8();
		}
		if (!b.enabled)
			args += QStringLiteral(" -s disabled");
		const QString key = b.file + QLatin1Char(':') + QString::number(b.line) + b.type + b.expression;
		session->send(QStringLiteral("breakpoint_set"), args, data, [this, key](const NodeP& n) {
			for (Breakpoint& bp : g_breakpoints)
				if (bp.file + QLatin1Char(':') + QString::number(bp.line) + bp.type + bp.expression == key)
					bp.id = n->attr("id");
		});
	}

	void removeFromEngine(const Breakpoint& b)
	{
		if (session && !b.id.isEmpty())
			session->send(QStringLiteral("breakpoint_remove"), QStringLiteral("-d %1").arg(b.id));
	}

	void toggleBreakpoint(const QString& file, int line)
	{
		syncBreakpointLines();
		for (int i = 0; i < g_breakpoints.size(); ++i)
			if (g_breakpoints[i].file == file && g_breakpoints[i].line == line && g_breakpoints[i].type != QLatin1String("exception"))
			{
				removeFromEngine(g_breakpoints[i]);
				g_breakpoints.removeAt(i);
				fillBreakpoints();
				redrawBreakpointMarkers();
				return;
			}
		Breakpoint b;
		b.file = file;
		b.line = line;
		g_breakpoints << b;
		setBreakpoint(static_cast<int>(g_breakpoints.size()) - 1);
		fillBreakpoints();
		redrawBreakpointMarkers();
	}

	void toggleBreakpointAtCaret()
	{
		const QString file = QString::fromStdString(host().currentPath());
		if (!QFileInfo(file).isAbsolute())
			return;
		toggleBreakpoint(file, static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))) + 1);
	}

	void fillBreakpoints()
	{
		breakpoints->setRowCount(static_cast<int>(g_breakpoints.size()));
		for (int i = 0; i < g_breakpoints.size(); ++i)
		{
			const Breakpoint& b = g_breakpoints[i];
			const QStringList cols{ b.type + (b.enabled ? QString() : QStringLiteral(" (disabled)")), b.file, b.type == QLatin1String("exception") ? QString() : QString::number(b.line), b.expression };
			for (int c = 0; c < 4; ++c)
				breakpoints->setItem(i, c, new QTableWidgetItem(cols[c]));
		}
	}

	void listBreakpoints()
	{
		syncBreakpointLines();
		fillBreakpoints();
		if (session)
			session->send(QStringLiteral("breakpoint_list"), QString(), QByteArray(), [](const NodeP&) {});
	}

	void deleteBreakpoint(int row)
	{
		if (row < 0 || row >= g_breakpoints.size())
			return;
		removeFromEngine(g_breakpoints[row]);
		g_breakpoints.removeAt(row);
		fillBreakpoints();
		redrawBreakpointMarkers();
	}

	// upstream TDebugBreakpointEditForm
	void editBreakpoint(int row)
	{
		Breakpoint b;
		if (row >= 0 && row < g_breakpoints.size())
			b = g_breakpoints[row];
		else
		{
			b.file = QString::fromStdString(host().currentPath());
			b.line = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))) + 1;
		}
		QDialog dlg(this);
		dlg.setObjectName(QStringLiteral("DBGpBreakpoint"));
		dlg.setWindowTitle(QStringLiteral("Breakpoint"));
		auto* form = new QFormLayout(&dlg);
		auto* type = new QComboBox(&dlg);
		type->setObjectName(QStringLiteral("type"));
		type->addItems({ QStringLiteral("line"), QStringLiteral("conditional"), QStringLiteral("exception") });
		type->setCurrentText(b.type);
		auto* file = new QLineEdit(b.file, &dlg);
		file->setObjectName(QStringLiteral("file"));
		auto* line = new QSpinBox(&dlg);
		line->setObjectName(QStringLiteral("line"));
		line->setRange(1, 10000000);
		line->setValue(std::max(1, b.line));
		auto* expression = new QLineEdit(b.expression, &dlg);
		expression->setObjectName(QStringLiteral("expression"));
		auto* enabled = new QCheckBox(QStringLiteral("Enabled"), &dlg);
		enabled->setObjectName(QStringLiteral("enabled"));
		enabled->setChecked(b.enabled);
		form->addRow(QStringLiteral("Type:"), type);
		form->addRow(QStringLiteral("File:"), file);
		form->addRow(QStringLiteral("Line:"), line);
		form->addRow(QStringLiteral("Condition / exception:"), expression);
		form->addRow(enabled);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		form->addRow(buttons);
		connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		if (row >= 0 && row < g_breakpoints.size())
		{
			removeFromEngine(g_breakpoints[row]);
			g_breakpoints.removeAt(row);
		}
		b.type = type->currentText();
		b.file = file->text();
		b.line = line->value();
		b.expression = expression->text();
		b.enabled = enabled->isChecked();
		b.id.clear();
		g_breakpoints << b;
		setBreakpoint(static_cast<int>(g_breakpoints.size()) - 1);
		fillBreakpoints();
		redrawBreakpointMarkers();
	}

	void setPanelVisible(bool show);
};

void Panel::setPanelVisible(bool show)
{
	visible = show;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(this));
	host().setMenuCheck(g_funcs[CMD_DEBUGGER], show);
}

Panel* panel()
{
	if (!g_panel)
	{
		g_panel = new Panel;
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "DBGp";
		dock.dlgID = CMD_DEBUGGER;
		dock.uMask = DWS_DF_CONT_BOTTOM;
		dock.pszModuleName = "DBGp.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		g_panel->listen();
		g_panel->setPanelVisible(!flag("Misc", "start_closed", false));
	}
	return g_panel;
}

void showTab(QWidget* (*which)(Panel*))
{
	Panel* p = panel();
	if (!p->visible)
		p->setPanelVisible(true);
	p->tabs->setCurrentWidget(which(p));
}

// upstream TConfigForm
void config()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("DBGpConfig"));
	dlg.setWindowTitle(QStringLiteral("DBGp Config"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* table = new QTableWidget(0, 4, &dlg);
	table->setObjectName(QStringLiteral("maps"));
	table->setHorizontalHeaderLabels({ QStringLiteral("Remote server IP"), QStringLiteral("IDE key"), QStringLiteral("Remote path"), QStringLiteral("Local path") });
	table->horizontalHeader()->setStretchLastSection(true);
	const QList<Map> current = maps();
	table->setRowCount(static_cast<int>(current.size()) + 3);
	for (int i = 0; i < current.size(); ++i)
	{
		table->setItem(i, 0, new QTableWidgetItem(current[i].ip));
		table->setItem(i, 1, new QTableWidgetItem(current[i].idekey));
		table->setItem(i, 2, new QTableWidgetItem(current[i].remote));
		table->setItem(i, 3, new QTableWidgetItem(current[i].local));
	}
	layout->addWidget(new QLabel(QStringLiteral("Path maps (Local path DBGP: fetches the remote source):"), &dlg));
	layout->addWidget(table, 1);
	auto* form = new QFormLayout;
	auto check = [&dlg, form](const char* k, const QString& text, bool def) {
		auto* c = new QCheckBox(text, &dlg);
		c->setObjectName(QLatin1String(k));
		c->setChecked(flag("Misc", k, def));
		form->addRow(c);
		return c;
	};
	auto* localSetup = check("local_setup", QStringLiteral("Local setup (the engine runs on this machine: no mapping)"), true);
	auto* useSource = check("use_source", QStringLiteral("Always use the source command"), false);
	auto* breakFirst = check("break_first_line", QStringLiteral("Break on the first line"), false);
	auto* refreshLocal = check("refresh_local", QStringLiteral("Refresh the local context at each stop"), false);
	auto* refreshGlobal = check("refresh_global", QStringLiteral("Refresh the global context at each stop"), false);
	auto* startClosed = check("start_closed", QStringLiteral("Start with the debugger window closed"), false);
	QObject::connect(localSetup, &QCheckBox::toggled, useSource, [useSource](bool on) { useSource->setEnabled(!on); });
	useSource->setEnabled(!localSetup->isChecked());
	auto spin = [&dlg, form](const char* section, const char* k, const QString& label, int def, int max) {
		auto* s = new QSpinBox(&dlg);
		s->setObjectName(QLatin1String(k));
		s->setRange(0, max);
		s->setValue(ini().getInt(section, k, def));
		form->addRow(label, s);
		return s;
	};
	auto* port = spin("Misc", "listen_port", QStringLiteral("Listen port:"), 9003, 65535);
	auto* maxDepth = spin("Features", "max_depth", QStringLiteral("Max depth:"), 3, 100);
	auto* maxChildren = spin("Features", "max_children", QStringLiteral("Max children:"), 15, 10000);
	auto* maxData = spin("Features", "max_data", QStringLiteral("Max data:"), 512, 10000000);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	ini().removeSection("Mapping");
	int n = 0;
	for (int r = 0; r < table->rowCount(); ++r)
	{
		QStringList cols;
		for (int c = 0; c < 4; ++c)
			cols << (table->item(r, c) ? table->item(r, c)->text().trimmed() : QString());
		if (cols.join(QString()).isEmpty())
			continue;
		ini().set("Mapping", "Map" + std::to_string(n++), cols.join(QLatin1Char(';')).toStdString());
	}
	for (auto [c, k] : { std::pair{ localSetup, "local_setup" }, std::pair{ useSource, "use_source" }, std::pair{ breakFirst, "break_first_line" },
			 std::pair{ refreshLocal, "refresh_local" }, std::pair{ refreshGlobal, "refresh_global" }, std::pair{ startClosed, "start_closed" } })
		ini().set("Misc", k, c->isChecked() ? "1" : "0");
	ini().setInt("Misc", "listen_port", port->value());
	ini().setInt("Features", "max_depth", maxDepth->value());
	ini().setInt("Features", "max_children", maxChildren->value());
	ini().setInt("Features", "max_data", maxData->value());
	ini().save();
	if (g_panel)
		g_panel->listen();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "A debugger client for the DBGp protocol (Xdebug for PHP). Xdebug 3: xdebug.mode=debug, xdebug.client_port=9003, xdebug.start_with_request=yes (or trigger).\nMaintained by Robert Di Pardo. GNU GPL v3.");
}

FuncItem* menuItems()
{
	struct Item { int cmd; const char* name; void (*fn)(); ShortcutKey* key; };
	const Item items[] = {
		{ CMD_DEBUGGER, "&Debugger", [] { Panel* p = panel(); p->setPanelVisible(!p->visible); }, nullptr },
		{ CMD_STEP_INTO, "Step &Into", [] { panel()->resume(QStringLiteral("step_into")); }, &g_keyStepInto },
		{ CMD_STEP_OVER, "Step &Over", [] { panel()->resume(QStringLiteral("step_over")); }, &g_keyStepOver },
		{ CMD_STEP_OUT, "Step O&ut", [] { panel()->resume(QStringLiteral("step_out")); }, &g_keyStepOut },
		{ CMD_RUN_TO, "Run &to", [] { panel()->runToCaret(); }, nullptr },
		{ CMD_RUN, "&Run", [] { panel()->resume(QStringLiteral("run")); }, &g_keyRun },
		{ CMD_STOP, "&Stop", [] { panel()->stopSession(); }, nullptr },
		{ CMD_EVAL, "&Eval", [] { panel()->evalPrompt(); }, &g_keyEval },
		{ CMD_BREAKPOINT, "Toggle &Breakpoint", [] { panel()->toggleBreakpointAtCaret(); }, &g_keyBreakpoint },
		{ CMD_LOCAL, "&Local Context", [] { showTab([](Panel* p) -> QWidget* { return p->local; }); }, nullptr },
		{ CMD_GLOBAL, "&Global Context", [] { showTab([](Panel* p) -> QWidget* { return p->global; }); }, nullptr },
		{ CMD_STACK, "Stac&k", [] { showTab([](Panel* p) -> QWidget* { return p->stack; }); }, nullptr },
		{ CMD_BREAKPOINTS, "Break&points", [] { showTab([](Panel* p) -> QWidget* { return p->breakpoints->parentWidget(); }); }, nullptr },
		{ CMD_WATCHES, "&Watches", [] { showTab([](Panel* p) -> QWidget* { return p->watches; }); }, nullptr },
		{ CMD_CONFIG, "&Config", config, nullptr },
		{ CMD_ABOUT, "&About...", about, nullptr },
	};
	for (const Item& i : items)
	{
		nplx::setItemName(g_funcs[i.cmd], i.name);
		g_funcs[i.cmd]._pFunc = i.fn;
		g_funcs[i.cmd]._pShKey = i.key;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
	{
		if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->linesAdded != 0 && g_panel)
			g_panel->syncBreakpointLines();
		return;
	}
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
		{
			int first = 0;
			if (host().npp(NPPM_ALLOCATEMARKER, 2, reinterpret_cast<LPARAM>(&first)))
			{
				g_markerBreak = first;
				g_markerArrow = first + 1;
			}
			defineMarkers(host().data()._scintillaMainHandle);
			defineMarkers(host().data()._scintillaSecondHandle);
			break;
		}
		case NPPN_BUFFERACTIVATED:
			if (g_panel)
			{
				g_panel->redrawBreakpointMarkers();
				if (g_panel->currentFile == QString::fromStdString(host().currentPath()) && g_panel->session)
				{
					g_panel->clearArrow();
					host().sci(SCI_MARKERADD, static_cast<WPARAM>(g_panel->currentLine - 1), g_markerArrow);
				}
			}
			break;
		case NPPN_SHUTDOWN:
			if (g_panel)
				g_panel->endSession(false);
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT int nplxDBGpListen()
{
	Panel* p = panel();
	p->listen();
	return p->server.isListening() ? p->server.serverPort() : -1;
}

NPLX_PLUGIN_EXPORT int nplxDBGpBreakpointCount() { return static_cast<int>(g_breakpoints.size()); }
NPLX_PLUGIN_EXPORT int nplxDBGpMarkerArrow() { return g_markerArrow; }
NPLX_PLUGIN_EXPORT int nplxDBGpMarkerBreak() { return g_markerBreak; }

NPLX_PLUGIN_ENTRY_POINTS("DBGp", menuItems(), CMD_COUNT, onNotify, onMessage)
