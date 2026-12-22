// The Python console: a dock with the output, the statement to run and its history. GPL v2 or later.
#pragma once
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <mutex>
#include <string>
#include <string_view>

class QComboBox;
class QLabel;
class QPushButton;
struct SCNotification;
namespace Scintilla { struct NotificationData; }

namespace pyscr
{
class Console : public QObject
{
	Q_OBJECT
public:
	explicit Console(QWidget* mainWindow);

	// any thread: shown at the next flush(), at the latest in the next turn of the event loop
	void write(std::string_view text, bool error);
	void flush(); // GUI thread, as everything below

	void clear();
	void show();
	void hide();
	bool shown() const;
	void* view() const { return _view; }
	void setColours();                         // after a change of the theme or of the settings
	void setPrompt(bool more);
	void setRunning(bool running);             // a statement of the console

	std::function<void(const std::string&)> run; // a line to run
	std::function<void()> stop;
	std::function<void(bool)> visibleChanged;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
	void notified(Scintilla::NotificationData* n);

private:
	struct Piece
	{
		std::string text;
		int style;
	};
	void append(std::string_view text, int style);
	void parseLines();
	void runLine();
	void openAt(ptrdiff_t position);
	ptrdiff_t sci(unsigned message, size_t w = 0, ptrdiff_t l = 0) const;

	QPointer<QWidget> _panel;
	QWidget* _view = nullptr;
	QLabel* _prompt = nullptr;
	QComboBox* _input = nullptr;
	QPushButton* _run = nullptr;
	bool _registered = false;
	bool _running = false;
	int _history = -1;
	QString _draft;
	ptrdiff_t _parsed = 0; // up to here the lines were searched for file names

	std::mutex _mutex;
	std::vector<Piece> _pending;
	size_t _pendingSize = 0;
	bool _posted = false;
};
}
