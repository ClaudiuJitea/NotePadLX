// NotePadLX rewrite of WakaTime for Notepad++ 5.1.2 by WakaTime / Alan Hamlett (C#, BSD 3-Clause).
//
// Coding time sent to WakaTime (or a compatible server) through wakatime-cli: a heartbeat when a document is edited
// (at most every 2 minutes for the same file) or saved; the heartbeats queued and handed to wakatime-cli every 10
// seconds, the extra ones on its standard input; the API key asked at the first start; the settings (API key, proxy,
// debug) in ~/.wakatime.cfg, shared with the other WakaTime plugins.
//
// NPLX: a rewrite in Qt of upstream's WakaTime, WakaTimePackage, Dependencies and forms; wakatime-cli for Linux
// (~/.wakatime/wakatime-cli-linux-<arch>, or wakatime-cli on the PATH) downloaded from its GitHub releases once the
// user agrees (upstream: downloaded, and updated at each start, without asking). Not taken over: the toolbar button.

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QCheckBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QDateTime>
#include <QProcess>
#include <QQueue>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>

#include <memory>
#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
const char* const kVersion = "5.1.2";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

QString homeLocation()
{
	const QString env = qEnvironmentVariable("WAKATIME_HOME");
	if (!env.isEmpty() && QFileInfo(env).isDir())
		return env;
	return QDir::homePath();
}

QString resourcesLocation()
{
	const QString p = homeLocation() + QStringLiteral("/.wakatime");
	QDir().mkpath(p);
	return p;
}

QString configPath() { return homeLocation() + QStringLiteral("/.wakatime.cfg"); }

QString arch()
{
	const QString a = QSysInfo::currentCpuArchitecture();
	if (a == QLatin1String("arm64"))
		return QStringLiteral("arm64");
	if (a == QLatin1String("arm"))
		return QStringLiteral("arm");
	if (a == QLatin1String("i386"))
		return QStringLiteral("386");
	return QStringLiteral("amd64");
}

QString cliLocation()
{
	const QString own = resourcesLocation() + QStringLiteral("/wakatime-cli-linux-") + arch();
	if (QFileInfo(own).isExecutable())
		return own;
	const QString plain = resourcesLocation() + QStringLiteral("/wakatime-cli");
	if (QFileInfo(plain).isExecutable())
		return plain;
	return QStandardPaths::findExecutable(QStringLiteral("wakatime-cli"));
}

// ~/.wakatime.cfg: an INI file ([settings] api_key, proxy, debug)
class Config
{
public:
	QString get(const QString& key, const QString& section = QStringLiteral("settings")) const
	{
		QFile f(configPath());
		if (!f.open(QIODevice::ReadOnly))
			return QString();
		QString current;
		for (QString line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
		{
			line = line.trimmed();
			if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
				current = line.mid(1, line.size() - 2).trimmed();
			else if (current.compare(section, Qt::CaseInsensitive) == 0)
			{
				const qsizetype eq = line.indexOf(QLatin1Char('='));
				if (eq > 0 && line.left(eq).trimmed() == key)
					return line.mid(eq + 1).trimmed();
			}
		}
		return QString();
	}

	bool getBool(const QString& key) const { return get(key).compare(QLatin1String("true"), Qt::CaseInsensitive) == 0; }

	// the value replaced in place, the rest of the file (comments, other sections) kept
	void set(const QString& section, const QString& key, const QString& value)
	{
		QFile f(configPath());
		QStringList lines;
		if (f.open(QIODevice::ReadOnly))
		{
			lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
			f.close();
			if (!lines.isEmpty() && lines.back().isEmpty())
				lines.removeLast();
		}
		QString current;
		int sectionEnd = -1;
		for (int i = 0; i < lines.size(); ++i)
		{
			const QString t = lines[i].trimmed();
			if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']')))
			{
				current = t.mid(1, t.size() - 2).trimmed();
				continue;
			}
			if (current.compare(section, Qt::CaseInsensitive) != 0)
				continue;
			sectionEnd = i + 1;
			const qsizetype eq = t.indexOf(QLatin1Char('='));
			if (eq > 0 && t.left(eq).trimmed() == key)
			{
				lines[i] = key + QStringLiteral(" = ") + value;
				return write(lines);
			}
		}
		if (sectionEnd < 0)
		{
			for (int i = 0; i < lines.size(); ++i)
				if (lines[i].trimmed().compare(QLatin1Char('[') + section + QLatin1Char(']'), Qt::CaseInsensitive) == 0)
					sectionEnd = i + 1;
		}
		if (sectionEnd < 0)
		{
			lines << QLatin1Char('[') + section + QLatin1Char(']');
			sectionEnd = static_cast<int>(lines.size());
		}
		lines.insert(sectionEnd, key + QStringLiteral(" = ") + value);
		write(lines);
	}

private:
	static void write(const QStringList& lines)
	{
		QFile f(configPath());
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
	}
} g_config;

bool validKey(const QString& key)
{
	static const QRegularExpression re(QStringLiteral("^(waka_)?[0-9A-F]{8}-?(?:[0-9A-F]{4}-?){3}[0-9A-F]{12}$"), QRegularExpression::CaseInsensitiveOption);
	return re.match(key.trimmed()).hasMatch();
}

QString logPath() { return resourcesLocation() + QStringLiteral("/notepadpp-wakatime.log"); }

void log(const QString& level, const QString& text)
{
	if (level == QLatin1String("DEBUG") && !g_config.getBool(QStringLiteral("debug")))
		return;
	QFile f(logPath());
	if (f.size() > 1024 * 1024)
		f.remove();
	if (f.open(QIODevice::Append))
		f.write(QStringLiteral("[%1] [%2] %3\n").arg(QDateTime::currentDateTime().toString(Qt::ISODate), level, text).toUtf8());
}

struct Heartbeat
{
	QString entity, time;
	int lines = 0, lineno = 0;
	bool isWrite = false;
	QJsonObject json() const
	{
		return QJsonObject{ { QStringLiteral("entity"), entity }, { QStringLiteral("lines-in-file"), lines }, { QStringLiteral("lineno"), lineno },
			{ QStringLiteral("time"), time.toDouble() }, { QStringLiteral("is_write"), isWrite } };
	}
};

QQueue<Heartbeat> g_queue;
QString g_lastFile;
qint64 g_lastHeartbeat = 0; // ms since epoch
QTimer* g_timer = nullptr;
QString g_editorVersion = QStringLiteral("0");
bool g_initialized = false;

// upstream ProcessHeartbeats: the first as arguments, the others as JSON on standard input
void processHeartbeats(bool wait)
{
	if (g_queue.isEmpty())
		return;
	const QString cli = cliLocation();
	if (cli.isEmpty())
		return;
	const Heartbeat first = g_queue.dequeue();
	QJsonArray extra;
	while (!g_queue.isEmpty())
		extra.append(g_queue.dequeue().json());
	QStringList args{ QStringLiteral("--key"), g_config.get(QStringLiteral("api_key")), QStringLiteral("--entity"), first.entity, QStringLiteral("--lines-in-file"),
		QString::number(first.lines), QStringLiteral("--lineno"), QString::number(first.lineno), QStringLiteral("--time"), first.time, QStringLiteral("--plugin"),
		QStringLiteral("notepadlx/%1 notepadpp-wakatime/%2").arg(g_editorVersion, QLatin1String(kVersion)) };
	if (first.isWrite)
		args << QStringLiteral("--write");
	if (!extra.isEmpty())
		args << QStringLiteral("--extra-heartbeats");
	QStringList shown = args;
	if (shown[1].size() > 4)
		shown[1] = QStringLiteral("XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXX") + shown[1].right(4);
	log(QStringLiteral("DEBUG"), QStringLiteral("[\"%1\", \"%2\"]").arg(cli, shown.join(QStringLiteral("\", \""))));
	auto* p = new QProcess;
	QObject::connect(p, &QProcess::finished, p, [p](int code) {
		if (code != 0)
			log(QStringLiteral("ERROR"), QStringLiteral("Could not send heartbeat. ") + QString::fromUtf8(p->readAllStandardOutput() + p->readAllStandardError()).trimmed());
		p->deleteLater();
	});
	QObject::connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart)
		{
			log(QStringLiteral("ERROR"), QStringLiteral("Could not start wakatime-cli: ") + p->errorString());
			p->deleteLater();
		}
	});
	p->start(cli, args);
	if (!extra.isEmpty())
		p->write(QJsonDocument(extra).toJson(QJsonDocument::Compact) + '\n');
	p->closeWriteChannel();
	if (wait)
		p->waitForFinished(10000);
}

// upstream HandleActivity
void handleActivity(bool isWrite)
{
	if (!g_initialized)
		return;
	const QString file = QString::fromStdString(host().currentPath());
	if (file.isEmpty())
		return;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	const bool enoughTime = g_lastHeartbeat < now - 2 * 60 * 1000;
	if (!isWrite && !g_lastFile.isEmpty() && !enoughTime && file == g_lastFile)
		return;
	g_lastFile = file;
	g_lastHeartbeat = now;
	Heartbeat h;
	h.entity = file;
	h.lineno = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))) + 1;
	h.lines = static_cast<int>(host().sci(SCI_GETLINECOUNT));
	h.time = QString::number(now / 1000) + QLatin1Char('.') + QStringLiteral("%1").arg((now % 1000) * 1000, 6, 10, QLatin1Char('0'));
	h.isWrite = isWrite;
	g_queue.enqueue(h);
}

bool apiKeyDialog(bool full)
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(full ? QStringLiteral("WakaTimeSettings") : QStringLiteral("WakaTimeApiKey"));
	dlg.setWindowTitle(full ? QStringLiteral("WakaTime Settings") : QStringLiteral("WakaTime API Key"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto* key = new QLineEdit(g_config.get(QStringLiteral("api_key")), &dlg);
	key->setObjectName(QStringLiteral("apiKey"));
	form->addRow(QStringLiteral("API key:"), key);
	QLineEdit* proxy = nullptr;
	QCheckBox* debug = nullptr;
	if (full)
	{
		proxy = new QLineEdit(g_config.get(QStringLiteral("proxy")), &dlg);
		proxy->setObjectName(QStringLiteral("proxy"));
		proxy->setPlaceholderText(QStringLiteral("https://user:pass@host:port"));
		form->addRow(QStringLiteral("Proxy:"), proxy);
		debug = new QCheckBox(QStringLiteral("Debug mode"), &dlg);
		debug->setObjectName(QStringLiteral("debug"));
		debug->setChecked(g_config.getBool(QStringLiteral("debug")));
		form->addRow(debug);
	}
	layout->addLayout(form);
	auto* link = new QLabel(QStringLiteral("<a href=\"https://wakatime.com/api-key\">Find your API key</a>"), &dlg);
	link->setOpenExternalLinks(true);
	layout->addWidget(link);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
		if (!validKey(key->text()))
		{
			nplx::messageBox("WakaTime", "Please enter valid Api Key.", true);
			return;
		}
		g_config.set(QStringLiteral("settings"), QStringLiteral("api_key"), key->text().trimmed());
		if (proxy)
			g_config.set(QStringLiteral("settings"), QStringLiteral("proxy"), proxy->text().trimmed());
		if (debug)
			g_config.set(QStringLiteral("settings"), QStringLiteral("debug"), debug->isChecked() ? QStringLiteral("true") : QStringLiteral("false"));
		dlg.accept();
	});
	return dlg.exec() == QDialog::Accepted;
}

QNetworkAccessManager* g_net = nullptr;

// upstream InstallCli, for Linux: the release zip, unzipped with unzip (or bsdtar)
void installCli()
{
	const QString name = QStringLiteral("wakatime-cli-linux-") + arch();
	const QString url = QStringLiteral("https://github.com/wakatime/wakatime-cli/releases/latest/download/") + name + QStringLiteral(".zip");
	if (!g_net)
		g_net = new QNetworkAccessManager(mainWindow());
	log(QStringLiteral("DEBUG"), QStringLiteral("Downloading ") + url);
	QNetworkRequest req{ QUrl(url) };
	req.setRawHeader("User-Agent", "github.com/wakatime/notepadpp-wakatime");
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	const QString proxy = g_config.get(QStringLiteral("proxy"));
	if (!proxy.isEmpty())
	{
		const QUrl p(proxy);
		g_net->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, p.host(), static_cast<quint16>(p.port(8080)), p.userName(), p.password()));
	}
	QNetworkReply* r = g_net->get(req);
	QObject::connect(r, &QNetworkReply::finished, r, [r, name] {
		r->deleteLater();
		if (r->error() != QNetworkReply::NoError)
		{
			log(QStringLiteral("ERROR"), QStringLiteral("Error downloading wakatime-cli: ") + r->errorString());
			nplx::messageBox("WakaTime", ("wakatime-cli could not be downloaded: " + r->errorString()
				+ "\nAre you behind a proxy? Set one in Plugins > WakaTime > Settings.").toStdString(), true);
			return;
		}
		const QString zip = resourcesLocation() + QStringLiteral("/") + name + QStringLiteral(".zip");
		QFile f(zip);
		if (!f.open(QIODevice::WriteOnly))
			return;
		f.write(r->readAll());
		f.close();
		QString program = QStandardPaths::findExecutable(QStringLiteral("unzip"));
		QStringList args{ QStringLiteral("-o"), zip, QStringLiteral("-d"), resourcesLocation() };
		if (program.isEmpty() && !(program = QStandardPaths::findExecutable(QStringLiteral("bsdtar"))).isEmpty())
			args = { QStringLiteral("-xf"), zip, QStringLiteral("-C"), resourcesLocation() };
		if (program.isEmpty() || QProcess::execute(program, args) != 0)
		{
			nplx::messageBox("WakaTime", ("wakatime-cli was downloaded to " + zip + " but could not be unpacked (unzip is needed).").toStdString(), true);
			return;
		}
		QFile::remove(zip);
		QFile cli(resourcesLocation() + QStringLiteral("/") + name);
		cli.setPermissions(cli.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
		log(QStringLiteral("INFO"), QStringLiteral("Finished installing wakatime-cli"));
	});
}

// upstream WakaTimePackage.Initialize
void initialize()
{
	const auto v = static_cast<unsigned long>(host().npp(NPPM_GETNPPVERSION));
	g_editorVersion = QStringLiteral("%1.%2").arg(v >> 16).arg(v & 0xFFFF);
	log(QStringLiteral("INFO"), QStringLiteral("Initializing WakaTime v") + QLatin1String(kVersion));
	g_initialized = true;
	g_lastHeartbeat = QDateTime::currentMSecsSinceEpoch() - 3 * 60 * 1000;
	if (!g_timer)
	{
		g_timer = new QTimer(mainWindow());
		QObject::connect(g_timer, &QTimer::timeout, [] { processHeartbeats(false); });
	}
	g_timer->start(10000);
	nplx::post([] {
		if (g_config.get(QStringLiteral("api_key")).isEmpty())
			apiKeyDialog(false);
		if (cliLocation().isEmpty()
			&& nplx::askYesNo("WakaTime", "WakaTime sends its heartbeats through wakatime-cli, which is not installed.\n\n"
				"Download wakatime-cli from its GitHub releases into ~/.wakatime now?"))
			installCli();
	});
}

void settings() { apiKeyDialog(true); }

FuncItem g_funcs[1];

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Settings");
	g_funcs[0]._pFunc = settings;
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	const bool fromHost = n->nmhdr.hwndFrom == host().data()._nppHandle;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			if (fromHost)
				initialize();
			break;
		case NPPN_FILESAVED:
			if (fromHost)
				handleActivity(true);
			break;
		case SCN_MODIFIED:
			if (!fromHost && (n->modificationType & SC_MOD_INSERTTEXT))
				handleActivity(false);
			break;
		case NPPN_SHUTDOWN:
			if (fromHost)
			{
				if (g_timer)
					g_timer->stop();
				processHeartbeats(true);
			}
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests: the queue handed to wakatime-cli now, waiting for it
NPLX_PLUGIN_EXPORT void nplxWakaTimeFlush() { processHeartbeats(true); }
NPLX_PLUGIN_EXPORT int nplxWakaTimeQueued() { return static_cast<int>(g_queue.size()); }

NPLX_PLUGIN_ENTRY_POINTS("WakaTime", menuItems(), 1, onNotify, onMessage)
