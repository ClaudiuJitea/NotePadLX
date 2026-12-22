// NotePadLX rewrite of the ActivityWatch watcher 1.0.0 by Filip Vrba (C#, BSD 3-Clause; parts after WakaTime's
// plugin by Alan Hamlett).
//
// Editor activity sent to a local ActivityWatch server (http://127.0.0.1:5600): while the window is active and the
// user not idle, a heartbeat (file, project, language, title) at most every few seconds into the bucket
// aw-watcher-notepadpp_<host>, of type app.editor.activity; the heartbeats queued in order and retried while the
// server is away; what is sent chosen in the settings (strict or extended payload, file, project path, language,
// file name, project name), and languages named by file extension.
//
// NPLX: a rewrite in Qt of upstream's Plugin, Tracking, Settings and ActivityWatchClient; HTTP by
// QNetworkAccessManager; idleness from the application's own keyboard and mouse events (upstream: Windows'
// GetLastInputInfo); the settings kept in upstream's AwWatcherNPP.json in the plugins' config folder.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QQueue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>
#include <string>

#include "NplxTheme.h"
#include "NplxPluginKit.h"

using nplx::host;

namespace
{
const char* const kClient = "aw-watcher-notepadpp";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

struct Settings
{
	bool enabled = true;
	QString payloadMode = QStringLiteral("strict");
	bool includeFile = true;
	bool includeProjectPath = false;
	bool includeLanguage = true;
	bool includeFilename = false;
	bool includeProjectName = false;
	int port = 5600;
	bool testing = false;
	int frequency = 5;
	int pulseTime = 20;
	int idle = 180;
	int queueCapacity = 1000;
	QMap<QString, QString> languages; // extension (lower case, no dot) -> language

	int effectivePort() const { return testing && port == 5600 ? 5666 : port; }

	// upstream Settings.Validate
	QString validate() const
	{
		if (payloadMode != QLatin1String("strict") && payloadMode != QLatin1String("extended"))
			return QStringLiteral("PayloadMode must be strict or extended.");
		if (port < 1 || port > 65535)
			return QStringLiteral("Port must be 1–65535.");
		if (frequency < 1 || frequency > 60)
			return QStringLiteral("FrequencySeconds must be 1–60.");
		if (pulseTime < frequency || pulseTime > 120)
			return QStringLiteral("PulseTimeSeconds must be between FrequencySeconds and 120.");
		if (idle < frequency || idle > 3600)
			return QStringLiteral("IdleSeconds must be between FrequencySeconds and 3600.");
		if (queueCapacity < 1 || queueCapacity > 10000)
			return QStringLiteral("QueueCapacity must be 1–10000.");
		return QString();
	}

	QJsonObject toJson() const
	{
		QJsonObject langs;
		for (auto it = languages.begin(); it != languages.end(); ++it)
			langs.insert(it.key(), it.value());
		return QJsonObject{ { QStringLiteral("Enabled"), enabled }, { QStringLiteral("PayloadMode"), payloadMode }, { QStringLiteral("IncludeFile"), includeFile },
			{ QStringLiteral("IncludeProjectPath"), includeProjectPath }, { QStringLiteral("IncludeLanguage"), includeLanguage },
			{ QStringLiteral("IncludeFilename"), includeFilename }, { QStringLiteral("IncludeProjectName"), includeProjectName }, { QStringLiteral("Port"), port },
			{ QStringLiteral("Testing"), testing }, { QStringLiteral("FrequencySeconds"), frequency }, { QStringLiteral("PulseTimeSeconds"), pulseTime },
			{ QStringLiteral("IdleSeconds"), idle }, { QStringLiteral("QueueCapacity"), queueCapacity }, { QStringLiteral("Languages"), langs } };
	}

	static Settings fromJson(const QJsonObject& o)
	{
		Settings s;
		s.enabled = o.value(QStringLiteral("Enabled")).toBool(s.enabled);
		s.payloadMode = o.value(QStringLiteral("PayloadMode")).toString(s.payloadMode);
		s.includeFile = o.value(QStringLiteral("IncludeFile")).toBool(s.includeFile);
		s.includeProjectPath = o.value(QStringLiteral("IncludeProjectPath")).toBool(s.includeProjectPath);
		s.includeLanguage = o.value(QStringLiteral("IncludeLanguage")).toBool(s.includeLanguage);
		s.includeFilename = o.value(QStringLiteral("IncludeFilename")).toBool(s.includeFilename);
		s.includeProjectName = o.value(QStringLiteral("IncludeProjectName")).toBool(s.includeProjectName);
		s.port = o.value(QStringLiteral("Port")).toInt(s.port);
		s.testing = o.value(QStringLiteral("Testing")).toBool(s.testing);
		s.frequency = o.value(QStringLiteral("FrequencySeconds")).toInt(s.frequency);
		s.pulseTime = o.value(QStringLiteral("PulseTimeSeconds")).toInt(s.pulseTime);
		s.idle = o.value(QStringLiteral("IdleSeconds")).toInt(s.idle);
		s.queueCapacity = o.value(QStringLiteral("QueueCapacity")).toInt(s.queueCapacity);
		const QJsonObject langs = o.value(QStringLiteral("Languages")).toObject();
		for (auto it = langs.begin(); it != langs.end(); ++it)
			s.languages.insert(it.key().toLower(), it.value().toString());
		return s;
	}
};

QString configPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/AwWatcherNPP.json"); }

// upstream Settings.Load: a missing file is made; a bad one stops tracking (never silently reset)
bool loadSettings(Settings& out, QString& error)
{
	QFile f(configPath());
	if (!f.exists())
	{
		QDir().mkpath(QFileInfo(f).absolutePath());
		QSaveFile save(configPath());
		if (save.open(QIODevice::WriteOnly))
		{
			save.write(QJsonDocument(Settings().toJson()).toJson());
			save.commit();
		}
		out = Settings();
		return true;
	}
	if (!f.open(QIODevice::ReadOnly))
	{
		error = QStringLiteral("Cannot read the settings.");
		return false;
	}
	QJsonParseError pe;
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
	if (!doc.isObject())
	{
		error = QStringLiteral("Settings must be a JSON object.");
		return false;
	}
	out = Settings::fromJson(doc.object());
	error = out.validate();
	return error.isEmpty();
}

bool saveSettings(const Settings& s)
{
	QDir().mkpath(QFileInfo(configPath()).absolutePath());
	QSaveFile save(configPath());
	if (!save.open(QIODevice::WriteOnly))
		return false;
	save.write(QJsonDocument(s.toJson()).toJson());
	return save.commit();
}

struct Activity
{
	QDateTime timestamp;
	QString file, language;
	bool startsInterval = false;
};

// upstream ProjectResolver: the nearest folder with .git, .hg or .svn, else the file's folder
QString resolveProject(const QString& file)
{
	if (!QFileInfo(file).isAbsolute())
		return QString();
	QDir dir = QFileInfo(file).absoluteDir();
	const QString start = dir.absolutePath();
	for (;;)
	{
		for (const char* marker : { ".git", ".hg", ".svn" })
			if (QFileInfo::exists(dir.filePath(QLatin1String(marker))))
				return dir.absolutePath();
		if (!dir.cdUp())
			break;
	}
	return start;
}

QString basename(const QString& value) { return value.mid(value.lastIndexOf(QLatin1Char('/')) + 1); }

QString activityTitle(const QString& file)
{
	if (file.isEmpty())
		return QStringLiteral("Activity (context unavailable)");
	return basename(file) + (QFileInfo(file).isAbsolute() ? QString() : QStringLiteral(" [unsaved]"));
}

// upstream BuildData (keys in upstream's order)
QByteArray heartbeatData(const Settings& s, const Activity& a)
{
	const QString file = s.includeFile ? a.file : QString();
	const QString project = s.includeProjectPath || (s.payloadMode == QLatin1String("extended") && s.includeProjectName) ? resolveProject(a.file) : QString();
	auto str = [](const QString& v) { return QJsonDocument(QJsonObject{ { QStringLiteral("v"), v } }).toJson(QJsonDocument::Compact).mid(5).chopped(1); };
	QByteArray data = "{\"file\":" + str(file) + ",\"project\":" + str(s.includeProjectPath ? project : QString()) + ",\"language\":" + str(s.includeLanguage ? a.language : QString())
		+ ",\"title\":" + str(activityTitle(file));
	if (s.payloadMode == QLatin1String("extended"))
	{
		if (s.includeFilename && s.includeFile)
			data += ",\"filename\":" + str(basename(file));
		if (s.includeProjectName)
			data += ",\"project_name\":" + str(basename(project));
	}
	return data + '}';
}

// upstream ActivityTracker
class Tracker
{
public:
	Settings settings;
	std::unique_ptr<Activity> last;
	qint64 lastTick = 0;

	std::unique_ptr<Activity> observe(const QString& file, QString language, bool active, qint64 ms)
	{
		if (!active || file.isEmpty())
		{
			last.reset();
			return nullptr;
		}
		const QString ext = QFileInfo(file).suffix().toLower();
		if (settings.languages.contains(ext))
			language = settings.languages.value(ext);
		if (last && last->file == file && last->language == language && ms - lastTick < settings.frequency * 1000LL)
			return nullptr;
		auto a = std::make_unique<Activity>();
		a->timestamp = QDateTime::currentDateTimeUtc();
		a->file = file;
		a->language = language;
		a->startsInterval = !last || ms - lastTick > (settings.frequency + 1) * 1000LL;
		last = std::make_unique<Activity>(*a);
		lastTick = ms;
		return a;
	}
};

// upstream HeartbeatWorker and ActivityWatchClient: one heartbeat at a time, in order, retried with backoff
class Sender : public QObject
{
public:
	Settings settings;
	QNetworkAccessManager net;
	QQueue<Activity> pending;
	bool busy = false;
	bool bucketReady = false;
	bool droppedGap = false;
	int dropped = 0;
	int retrySeconds = 1;
	QString status = QStringLiteral("Not initialized.");
	QTimer retry;
	QString hostname = QHostInfo::localHostName();

	Sender()
	{
		net.setProxy(QNetworkProxy::NoProxy);
		net.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
		retry.setSingleShot(true);
		connect(&retry, &QTimer::timeout, this, [this] { pump(); });
	}

	QUrl url(const QString& path) const
	{
		return QUrl(QStringLiteral("http://127.0.0.1:%1/api/0/buckets/").arg(settings.effectivePort())
			+ QString::fromLatin1(QUrl::toPercentEncoding(QLatin1String(kClient) + QLatin1Char('_') + hostname)) + path);
	}

	void enqueue(Activity a)
	{
		if (pending.size() >= settings.queueCapacity)
		{
			++dropped;
			droppedGap = true;
			return;
		}
		if (droppedGap)
			a.startsInterval = true;
		droppedGap = false;
		pending.enqueue(a);
		pump();
	}

	void failed(const QString& why)
	{
		busy = false;
		status = QStringLiteral("ActivityWatch unavailable (%1); queued=%2; retry in %3s.").arg(why).arg(pending.size()).arg(retrySeconds);
		retry.start(retrySeconds * 1000);
		retrySeconds = std::min(30, retrySeconds * 2);
	}

	QNetworkReply* post(const QUrl& u, const QByteArray& body)
	{
		QNetworkRequest req(u);
		req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		req.setTransferTimeout(2000);
		return net.post(req, body);
	}

	static int statusOf(QNetworkReply* r) { return r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); }

	void pump()
	{
		if (busy || pending.isEmpty() || retry.isActive())
			return;
		busy = true;
		if (!bucketReady)
		{
			const QByteArray body = QJsonDocument(QJsonObject{ { QStringLiteral("client"), QLatin1String(kClient) }, { QStringLiteral("hostname"), hostname },
													  { QStringLiteral("type"), QStringLiteral("app.editor.activity") } })
										.toJson(QJsonDocument::Compact);
			QNetworkReply* r = post(url(QString()), body);
			connect(r, &QNetworkReply::finished, this, [this, r] {
				r->deleteLater();
				const int code = statusOf(r);
				if (code == 304)
				{
					// an existing bucket: its type checked
					QNetworkRequest req(url(QString()));
					req.setTransferTimeout(2000);
					QNetworkReply* g = net.get(req);
					connect(g, &QNetworkReply::finished, this, [this, g] {
						g->deleteLater();
						const QJsonObject meta = QJsonDocument::fromJson(g->readAll()).object();
						if (statusOf(g) / 100 != 2 || meta.value(QStringLiteral("type")).toString() != QLatin1String("app.editor.activity"))
							return failed(QStringLiteral("existing bucket has an incompatible type"));
						bucketReady = true;
						busy = false;
						pump();
					});
					return;
				}
				if (code / 100 != 2)
					return failed(code ? QStringLiteral("HTTP %1").arg(code) : r->errorString());
				bucketReady = true;
				busy = false;
				pump();
			});
			return;
		}
		const Activity& a = pending.head();
		const QByteArray body = "{\"timestamp\":\"" + a.timestamp.toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzzZ")).toLatin1() + "\",\"duration\":0,\"data\":"
			+ heartbeatData(settings, a) + '}';
		QNetworkReply* r = post(url(QStringLiteral("/heartbeat?pulsetime=%1").arg(a.startsInterval ? 0 : settings.pulseTime)), body);
		connect(r, &QNetworkReply::finished, this, [this, r] {
			r->deleteLater();
			const int code = statusOf(r);
			if (code == 404)
			{
				bucketReady = false; // the server restarted or the bucket was removed: made again
				return failed(QStringLiteral("bucket missing"));
			}
			if (code / 100 != 2)
				return failed(code ? QStringLiteral("HTTP %1").arg(code) : r->errorString());
			if (!pending.isEmpty())
				pending.dequeue();
			if (retrySeconds > 1)
				status = QStringLiteral("ActivityWatch connection restored.");
			retrySeconds = 1;
			busy = false;
			pump();
		});
	}
};

// keyboard and mouse use in the application, for idleness
class InputWatch : public QObject
{
public:
	QElapsedTimer last;
	InputWatch() { last.start(); }
	bool eventFilter(QObject*, QEvent* e) override
	{
		switch (e->type())
		{
			case QEvent::KeyPress:
			case QEvent::MouseButtonPress:
			case QEvent::MouseMove:
			case QEvent::Wheel:
				last.restart();
				break;
			default: break;
		}
		return false;
	}
};

std::unique_ptr<Sender> g_sender;
Tracker g_tracker;
Settings g_settings;
QTimer* g_timer = nullptr;
InputWatch* g_input = nullptr;
QElapsedTimer g_clock;
QString g_status = QStringLiteral("Not initialized.");
bool g_forceActive = false; // the tests: the window counts as active

void sample()
{
	if (!g_sender)
		return;
	const bool active = g_forceActive || (QApplication::activeWindow() == mainWindow() && g_input && g_input->last.elapsed() < g_settings.idle * 1000LL);
	if (!active)
	{
		g_tracker.observe(QString(), QString(), false, g_clock.elapsed());
		return;
	}
	QString file = QString::fromStdString(host().currentPath());
	int lang = 0;
	host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
	wchar_t name[256] = {};
	if (host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(lang), 0) < 255)
		host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(name));
	QString language = QString::fromWCharArray(name);
	if (language.isEmpty())
		language = QStringLiteral("Text");
	if (auto a = g_tracker.observe(file, language, true, g_clock.elapsed()))
		g_sender->enqueue(*a);
}

// upstream ApplySettings
void apply(const Settings& s)
{
	if (g_timer)
		g_timer->stop();
	QQueue<Activity> pending;
	if (g_sender)
		pending = g_sender->pending;
	g_sender.reset();
	g_settings = s;
	g_tracker = Tracker();
	g_tracker.settings = s;
	if (!s.enabled)
	{
		g_status = QStringLiteral("Tracking stopped by settings; pending observations discarded.");
		return;
	}
	g_sender = std::make_unique<Sender>();
	g_sender->settings = s;
	g_sender->pending = pending;
	if (!g_timer)
	{
		g_timer = new QTimer(mainWindow());
		QObject::connect(g_timer, &QTimer::timeout, [] { sample(); });
	}
	g_timer->start(1000);
	g_status = QStringLiteral("Tracking enabled on loopback port %1.").arg(s.effectivePort());
	g_sender->status = g_status;
	g_sender->pump();
	sample();
}

void initialize()
{
	if (!g_input)
	{
		g_input = new InputWatch;
		g_input->setParent(qApp);
		qApp->installEventFilter(g_input);
	}
	g_clock.start();
	Settings s;
	QString error;
	if (!loadSettings(s, error))
	{
		g_status = QStringLiteral("Tracking stopped: ") + error;
		return;
	}
	apply(s);
}

// upstream SettingsForm
void editSettings()
{
	Settings s = g_settings;
	QString warning;
	if (!loadSettings(s, warning))
		warning = QStringLiteral("Saved settings could not be loaded. Review all values before saving.");
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ActivityWatchSettings"));
	dlg.setWindowTitle(QStringLiteral("ActivityWatch settings"));
	auto* layout = new QVBoxLayout(&dlg);
	if (!warning.isEmpty())
		layout->addWidget(new QLabel(warning, &dlg));
	auto* form = new QFormLayout;
	auto check = [&dlg, form](const char* name, const QString& text, bool value) {
		auto* c = new QCheckBox(text, &dlg);
		c->setObjectName(QLatin1String(name));
		c->setChecked(value);
		form->addRow(c);
		return c;
	};
	auto* enabled = check("enabled", QStringLiteral("Tracking enabled"), s.enabled);
	auto* payload = new QComboBox(&dlg);
	payload->setObjectName(QStringLiteral("payloadMode"));
	payload->addItems({ QStringLiteral("strict"), QStringLiteral("extended") });
	payload->setCurrentText(s.payloadMode);
	form->addRow(QStringLiteral("Payload:"), payload);
	auto* includeFile = check("includeFile", QStringLiteral("Send the file path"), s.includeFile);
	auto* includeProjectPath = check("includeProjectPath", QStringLiteral("Send the project path"), s.includeProjectPath);
	auto* includeLanguage = check("includeLanguage", QStringLiteral("Send the language"), s.includeLanguage);
	auto* includeFilename = check("includeFilename", QStringLiteral("Send the file name (extended)"), s.includeFilename);
	auto* includeProjectName = check("includeProjectName", QStringLiteral("Send the project name (extended)"), s.includeProjectName);
	auto spin = [&dlg, form](const char* name, const QString& label, int min, int max, int value) {
		auto* sp = new QSpinBox(&dlg);
		sp->setObjectName(QLatin1String(name));
		sp->setRange(min, max);
		sp->setValue(value);
		form->addRow(label, sp);
		return sp;
	};
	auto* port = spin("port", QStringLiteral("Port:"), 1, 65535, s.port);
	auto* frequency = spin("frequency", QStringLiteral("Heartbeat every (s):"), 1, 60, s.frequency);
	auto* pulse = spin("pulseTime", QStringLiteral("Pulse time (s):"), 1, 120, s.pulseTime);
	auto* idle = spin("idle", QStringLiteral("Idle after (s):"), 1, 3600, s.idle);
	auto* queue = spin("queueCapacity", QStringLiteral("Queue capacity:"), 1, 10000, s.queueCapacity);
	auto updateEnabled = [=] {
		const bool extended = payload->currentText() == QLatin1String("extended");
		includeFilename->setEnabled(extended && includeFile->isChecked());
		includeProjectName->setEnabled(extended);
	};
	updateEnabled();
	QObject::connect(payload, &QComboBox::currentTextChanged, &dlg, updateEnabled);
	QObject::connect(includeFile, &QCheckBox::toggled, &dlg, updateEnabled);
	layout->addLayout(form);
	layout->addWidget(new QLabel(QStringLiteral("Languages by file extension:"), &dlg));
	auto* table = new QTableWidget(0, 2, &dlg);
	table->setObjectName(QStringLiteral("languages"));
	table->setHorizontalHeaderLabels({ QStringLiteral("Extension"), QStringLiteral("Language") });
	table->horizontalHeader()->setStretchLastSection(true);
	for (auto it = s.languages.begin(); it != s.languages.end(); ++it)
	{
		const int r = table->rowCount();
		table->insertRow(r);
		table->setItem(r, 0, new QTableWidgetItem(it.key()));
		table->setItem(r, 1, new QTableWidgetItem(it.value()));
	}
	table->insertRow(table->rowCount());
	layout->addWidget(table, 1);
	auto* error = new QLabel(&dlg);
	error->setObjectName(QStringLiteral("error"));
	error->setStyleSheet(nplx::textColorSheet(nplx::errorColor()));
	layout->addWidget(error);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(table, &QTableWidget::cellChanged, &dlg, [table](int row) {
		if (row == table->rowCount() - 1)
			table->insertRow(table->rowCount());
	});
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
		Settings n;
		n.enabled = enabled->isChecked();
		n.payloadMode = payload->currentText();
		n.includeFile = includeFile->isChecked();
		n.includeProjectPath = includeProjectPath->isChecked();
		n.includeLanguage = includeLanguage->isChecked();
		n.includeFilename = includeFilename->isChecked();
		n.includeProjectName = includeProjectName->isChecked();
		n.port = port->value();
		n.testing = s.testing;
		n.frequency = frequency->value();
		n.pulseTime = pulse->value();
		n.idle = idle->value();
		n.queueCapacity = queue->value();
		// upstream BuildLanguages
		for (int r = 0; r < table->rowCount(); ++r)
		{
			QString ext = table->item(r, 0) ? table->item(r, 0)->text().trimmed() : QString();
			const QString language = table->item(r, 1) ? table->item(r, 1)->text().trimmed() : QString();
			if (ext.isEmpty() && language.isEmpty())
				continue;
			if (ext.startsWith(QLatin1Char('.')))
				ext.remove(0, 1);
			if (ext.isEmpty() || language.isEmpty())
				return error->setText(QStringLiteral("Language row %1: enter both an extension and a language.").arg(r + 1));
			static const QRegularExpression bad(QStringLiteral("[\\s.\\\\/:*?\"<>|]"));
			if (ext.contains(bad))
				return error->setText(QStringLiteral("Language row %1: use one extension, such as py, without wildcards or paths.").arg(r + 1));
			if (n.languages.contains(ext.toLower()))
				return error->setText(QStringLiteral("Language row %1: extension '%2' is already listed.").arg(r + 1).arg(ext));
			n.languages.insert(ext.toLower(), language);
		}
		const QString invalid = n.validate();
		if (!invalid.isEmpty())
			return error->setText(invalid);
		if (!saveSettings(n))
			return error->setText(QStringLiteral("The settings file is not writable."));
		apply(n);
		dlg.accept();
	});
	dlg.exec();
}

void openDashboard() { QDesktopServices::openUrl(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(g_settings.effectivePort()))); }

void showStatus()
{
	const QString text = (g_sender ? g_sender->status : g_status) + QStringLiteral("\nQueued: %1; dropped: %2\nConfig: %3")
		.arg(g_sender ? g_sender->pending.size() : 0).arg(g_sender ? g_sender->dropped : 0).arg(configPath());
	nplx::messageBox("ActivityWatch watcher", text.toStdString());
}

FuncItem g_funcs[3];

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Settings...");
	g_funcs[0]._pFunc = editSettings;
	nplx::setItemName(g_funcs[1], "Open ActivityWatch");
	g_funcs[1]._pFunc = openDashboard;
	nplx::setItemName(g_funcs[2], "Status");
	g_funcs[2]._pFunc = showStatus;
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
		case NPPN_SHUTDOWN:
			if (fromHost)
			{
				if (g_timer)
					g_timer->stop();
				g_sender.reset();
			}
			break;
		case NPPN_FILESAVED:
		case NPPN_BUFFERACTIVATED:
		case NPPN_LANGCHANGED:
			if (fromHost)
				sample();
			break;
		case SCN_CHARADDED:
		case SCN_MODIFIED:
			if (!fromHost)
				sample();
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT void nplxActivityWatchStart()
{
	g_forceActive = true;
	initialize();
}
NPLX_PLUGIN_EXPORT const char* nplxActivityWatchStatus()
{
	static std::string out;
	out = (g_sender ? g_sender->status : g_status).toStdString();
	return out.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("ActivityWatch", menuItems(), 3, onNotify, onMessage)
