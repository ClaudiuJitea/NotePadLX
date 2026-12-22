// LogRAM for NotePadLX: advanced search and "Open SSH log". MIT license.

#include "Dialogs.h"

#include "NplxPluginKit.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

namespace logram
{
AdvancedDialog::AdvancedDialog(const QString& query, bool chinese, QWidget* parent) : QDialog(parent)
{
	const auto L = [chinese](const char* zh, const char* en) { return QString::fromUtf8(chinese ? zh : en); };
	setObjectName(QStringLiteral("LogRAMAdvanced"));
	setWindowTitle(L("高级搜索", "Advanced search"));
	resize(420, 400);
	auto* root = new QVBoxLayout(this);
	auto* hint = new QLabel(L("匹配规则：包含任一“包含”关键词，且不含任何“排除”关键词。",
							  "Match rule: contains any \"include\" keyword and none of the \"exclude\" keywords."), this);
	hint->setWordWrap(true);
	root->addWidget(hint);
	const auto list = [&](const QString& title, const QString& add, const char* name) {
		root->addWidget(new QLabel(title, this));
		auto* area = new QScrollArea(this);
		area->setObjectName(QString::fromLatin1(name));
		area->setWidgetResizable(true);
		auto* inner = new QWidget(area);
		auto* box = new QVBoxLayout(inner);
		box->setContentsMargins(4, 4, 4, 4);
		box->addStretch(1);
		area->setWidget(inner);
		root->addWidget(area, 1);
		auto* button = new QPushButton(add, this);
		button->setObjectName(QString::fromLatin1(name) + QStringLiteral("Add"));
		button->setAutoDefault(false);
		root->addWidget(button, 0, Qt::AlignLeft);
		connect(button, &QPushButton::clicked, this, [this, box] { addRow(box, {}, true); });
		return box;
	};
	_include = list(L("包含任一（OR）", "Include any (OR)"), L("+ 添加包含", "+ Add include"), "include");
	_exclude = list(L("排除任一（NOT）", "Exclude any (NOT)"), L("+ 添加排除", "+ Add exclude"), "exclude");
	auto* buttons = new QDialogButtonBox(this);
	QPushButton* go = buttons->addButton(L("搜索", "Search"), QDialogButtonBox::AcceptRole);
	go->setObjectName(QStringLiteral("search"));
	go->setDefault(true);
	buttons->addButton(L("关闭", "Close"), QDialogButtonBox::RejectRole);
	root->addWidget(buttons);

	QStringList in, out;
	if (!parseAdvanced(query, in, out))
	{
		in.clear();
		out.clear();
	}
	if (in.isEmpty())
		in += QString();
	if (out.isEmpty())
		out += QString();
	for (const QString& t : std::as_const(in))
		addRow(_include, t, false);
	for (const QString& t : std::as_const(out))
		addRow(_exclude, t, false);
	if (auto* first = _include->parentWidget()->findChild<QLineEdit*>())
		first->setFocus();

	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(buttons, &QDialogButtonBox::accepted, this, [this, L] {
		const auto collect = [](QVBoxLayout* box) {
			QStringList r;
			for (int i = 0; i < box->count(); ++i)
				if (QWidget* row = box->itemAt(i)->widget())
					if (const auto* e = row->findChild<QLineEdit*>(); e && !row->isHidden() && !e->text().trimmed().isEmpty())
						r += e->text().trimmed();
			return r;
		};
		const QStringList i = collect(_include), x = collect(_exclude);
		if (i.isEmpty() && x.isEmpty())
		{
			nplx::messageBox(L("无法搜索", "Cannot search").toStdString(),
				L("请至少填写一个包含或排除关键词。", "Please add at least one include or exclude keyword.").toStdString(), true);
			return;
		}
		_result = formatAdvanced(i, x);
		accept();
	});
}

void AdvancedDialog::addRow(QVBoxLayout* to, const QString& text, bool focus)
{
	auto* row = new QWidget(to->parentWidget());
	auto* h = new QHBoxLayout(row);
	h->setContentsMargins(0, 0, 0, 0);
	auto* edit = new QLineEdit(text, row);
	auto* remove = new QToolButton(row);
	remove->setText(QStringLiteral("×"));
	h->addWidget(edit, 1);
	h->addWidget(remove);
	to->insertWidget(to->count() - 1, row);
	connect(remove, &QToolButton::clicked, row, [row] {
		row->hide();
		row->deleteLater();
	});
	if (focus)
		edit->setFocus();
}

SshDialog::SshDialog(const QString& workerDir, bool chinese, QWidget* parent) : QDialog(parent), _chinese(chinese), _workerDir(workerDir)
{
	setObjectName(QStringLiteral("LogRAMSsh"));
	setWindowTitle(L("打开 SSH 日志", "Open SSH log"));
	resize(720, 520);
	auto* root = new QVBoxLayout(this);
	auto* hostRow = new QHBoxLayout;
	hostRow->addWidget(new QLabel(L("主机", "Host"), this));
	_hosts = new QComboBox(this);
	_hosts->setObjectName(QStringLiteral("host"));
	_hosts->setEditable(true);
	hostRow->addWidget(_hosts, 1);
	root->addLayout(hostRow);
	auto* config = new QLabel(sshConfigPath(), this);
	config->setEnabled(false);
	root->addWidget(config);
	auto* pathRow = new QHBoxLayout;
	_path = new QLineEdit(QStringLiteral("~"), this);
	_path->setObjectName(QStringLiteral("path"));
	_browse = new QPushButton(L("浏览", "Browse"), this);
	_browse->setObjectName(QStringLiteral("browse"));
	_browse->setAutoDefault(false);
	_up = new QPushButton(QStringLiteral("↑"), this);
	_up->setAutoDefault(false);
	_up->setMaximumWidth(36);
	_up->setEnabled(false);
	_up->setToolTip(L("上级目录", "Parent folder"));
	pathRow->addWidget(_path, 1);
	pathRow->addWidget(_browse);
	pathRow->addWidget(_up);
	root->addLayout(pathRow);
	_files = new QListWidget(this);
	_files->setObjectName(QStringLiteral("files"));
	_files->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	root->addWidget(_files, 1);
	_status = new QLabel(this);
	_status->setObjectName(QStringLiteral("status"));
	_status->setWordWrap(true);
	root->addWidget(_status);
	auto* hint = new QLabel(L("远程 Linux 需要 Python 3.7+。需要 SSH 密钥或 ssh-agent 登录，首次连接请先在终端运行 ssh 主机名，核对主机指纹。向下滚动搜索结果会加载下一批，每批最多约 10 MiB，单行最多 16 KiB。",
							  "Python 3.7+ is required on the remote Linux. SSH key or ssh-agent authentication is required. First run ssh HOST in a terminal to verify its host key. Scroll down to load more matches, up to about 10 MiB per batch (16 KiB per line)."), this);
	hint->setWordWrap(true);
	root->addWidget(hint);
	auto* buttons = new QDialogButtonBox(this);
	_open = buttons->addButton(L("打开 SSH 日志", "Open SSH log"), QDialogButtonBox::ActionRole);
	_open->setObjectName(QStringLiteral("open"));
	_open->setAutoDefault(false);
	buttons->addButton(L("取消", "Cancel"), QDialogButtonBox::RejectRole)->setAutoDefault(false);
	root->addWidget(buttons);

	_hosts->addItems(sshHosts(sshConfigPath()));
	_hosts->setCurrentIndex(_hosts->count() > 0 ? 0 : -1);

	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(_open, &QPushButton::clicked, this, [this] { open(); });
	connect(_browse, &QPushButton::clicked, this, [this] { browse(_path->text()); });
	connect(_up, &QPushButton::clicked, this, [this] { browse(_parentPath); });
	connect(_path, &QLineEdit::returnPressed, this, [this] { browse(_path->text()); });
	_typing.setSingleShot(true);
	_typing.setInterval(250);
	connect(&_typing, &QTimer::timeout, this, [this] { browse(_path->text(), true); });
	connect(_path, &QLineEdit::textChanged, this, [this] {
		if (!_quiet && !_busy && _session && _session->connected())
			_typing.start();
	});
	connect(_files, &QListWidget::itemSelectionChanged, this, [this] {
		const QListWidgetItem* i = _files->currentItem();
		if (i && i->isSelected() && !i->data(Qt::UserRole + 1).toBool())
		{
			++_generation;
			setPath(i->data(Qt::UserRole).toString());
		}
	});
	connect(_files, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) {
		if (_busy)
			return;
		if (i->data(Qt::UserRole + 1).toBool())
			browse(i->data(Qt::UserRole).toString());
		else
			open();
	});
}

void SshDialog::setPath(const QString& p)
{
	_quiet = true;
	_path->setText(p);
	_quiet = false;
}

void SshDialog::setBusy(bool busy)
{
	_busy = busy;
	for (QWidget* w : std::initializer_list<QWidget*> { _hosts, _path, _files, _browse, _open })
		w->setEnabled(!busy);
	_up->setEnabled(!busy && !_parentPath.isEmpty());
	if (busy)
		_status->setText(L("加载中", "Loading"));
}

void SshDialog::withSession(std::function<void()> then)
{
	const QString host = _hosts->currentText().trimmed();
	if (_session && _session->connected() && _session->host() == host)
		return then();
	// the old one is dropped outside of its own callbacks
	_session = std::make_shared<SshSession>(_workerDir);
	_session->connectTo(host, [this, then](const QString& error) {
		if (error.isEmpty())
			return then();
		QMetaObject::invokeMethod(this, [this, error] {
			_session.reset();
			_files->clear();
			setBusy(false);
			_status->setText(error);
		}, Qt::QueuedConnection);
	});
}

void SshDialog::browse(const QString& path, bool filter)
{
	if (_busy)
		return;
	_typing.stop();
	const int generation = ++_generation;
	_status->setText(L("加载中", "Loading"));
	withSession([this, path, filter, generation] {
		_session->request(QStringLiteral("list"), { { QStringLiteral("path"), path }, { QStringLiteral("filter"), filter } },
			[this, filter, generation](const QJsonObject& o, const QString& error, bool cancelled) {
				if (cancelled || generation != _generation)
					return;
				_files->clear();
				if (!error.isEmpty())
				{
					_status->setText(error);
					return;
				}
				QString dir = o.value(QLatin1String("path")).toString();
				if (!filter && o.value(QLatin1String("prefix")).toString().isEmpty())
					setPath(dir.endsWith(QLatin1Char('/')) ? dir : dir + QLatin1Char('/'));
				_parentPath = o.value(QLatin1String("parent")).toString();
				const QJsonArray entries = o.value(QLatin1String("entries")).toArray();
				for (const QJsonValue& v : entries)
				{
					const QJsonObject e = v.toObject();
					const bool folder = e.value(QLatin1String("isDirectory")).toBool();
					const QString name = e.value(QLatin1String("name")).toString();
					auto* i = new QListWidgetItem(folder ? name + QLatin1Char('/')
														 : QStringLiteral("%1  (%2 B)").arg(name, QLocale(QLocale::English).toString(e.value(QLatin1String("size")).toInteger())), _files);
					i->setData(Qt::UserRole, e.value(QLatin1String("path")).toString());
					i->setData(Qt::UserRole + 1, folder);
				}
				_status->setText(o.value(QLatin1String("limited")).toBool()
						? L("仅显示前 1000 项；可直接输入完整路径。", "Showing up to 1,000 entries; enter a full path to access other files.")
						: L("就绪", "Ready"));
				_up->setEnabled(!_parentPath.isEmpty());
			});
	});
}

void SshDialog::open()
{
	if (_busy)
		return;
	++_generation;
	setBusy(true);
	withSession([this] {
		auto log = std::make_shared<SshLog>();
		log->session = _session;
		log->target = { _session->host(), _path->text() };
		log->open([this, log](const QString& error, bool cancelled) {
			setBusy(false);
			if (cancelled)
				return;
			if (!error.isEmpty())
			{
				_status->setText(error);
				return;
			}
			_log = log;
			accept();
		});
	});
}
}
