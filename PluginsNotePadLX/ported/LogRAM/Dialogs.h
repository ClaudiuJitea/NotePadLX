// LogRAM for NotePadLX: the dialogs. MIT license.
#pragma once

#include "SshLog.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QVBoxLayout;

namespace logram
{
class AdvancedDialog : public QDialog
{
public:
	AdvancedDialog(const QString& query, bool chinese, QWidget* parent);
	QString query() const { return _result; }

private:
	void addRow(QVBoxLayout* to, const QString& text, bool focus);
	QVBoxLayout *_include, *_exclude;
	QString _result;
};

class SshDialog : public QDialog
{
public:
	SshDialog(const QString& workerDir, bool chinese, QWidget* parent);
	~SshDialog() override
	{
		if (!_log && _session)
			_session->shutdown();
	}
	std::shared_ptr<SshLog> log() const { return _log; }

private:
	void withSession(std::function<void()> then);
	void browse(const QString& path, bool filter = false);
	void open();
	void setBusy(bool busy);
	void setPath(const QString& p);
	QString L(const char* zh, const char* en) const { return QString::fromUtf8(_chinese ? zh : en); }

	bool _chinese, _busy = false, _quiet = false;
	QString _workerDir, _parentPath;
	QComboBox* _hosts;
	QLineEdit* _path;
	QListWidget* _files;
	QLabel* _status;
	QPushButton *_browse, *_up, *_open;
	std::shared_ptr<SshSession> _session;
	std::shared_ptr<SshLog> _log;
	QTimer _typing;
	int _generation = 0;
};
}
