// NppStripIpAndHost (https://github.com/larreblarsson/NppStripIpAndHost), ported to NotePadLX (Linux).
// Copyright Tomas Larsson. GPL v2 (see LICENSE).
// NPLX: the same regular expressions and replacements; the settings dialog is a QDialog (the settings are kept for
// the session, as upstream).

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include <map>
#include <regex>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	std::map<void*, std::string> previousTextStates;
	bool replaceOctet[4] = { true, true, true, true };
	std::string replaceStr[4] = { "qqq", "xxx", "yyy", "zzz" };
	bool replaceIpv6 = true;
	std::string ipv6ReplaceStr = "2001:db8:0:0:0:0:0:1";
	bool replaceHost = true;
	std::string hostReplaceStr = "hostname.com";

	FuncItem funcItem[3];

	void StripIPsAndHostnames()
	{
		const nplx::Host& h = nplx::host();
		h.setStatus("Stripping IPs and Hostnames. Please wait...");
		QApplication::setOverrideCursor(Qt::WaitCursor);
		struct RestoreCursor { ~RestoreCursor() { QApplication::restoreOverrideCursor(); } } restore;

		if (h.sci(SCI_GETLENGTH) <= 0)
		{
			h.setStatus("Ready");
			return;
		}
		const std::string textContent = h.text();
		void* docPointer = reinterpret_cast<void*>(h.sci(SCI_GETDOCPOINTER));
		previousTextStates[docPointer] = textContent; // File the backup under this specific ID

		try
		{
			std::regex hostRegex(R"(\b(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]{2,6}\b)");
			std::regex ipv4Regex(R"(\b(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})\b)");
			std::regex ipv6Regex(R"((?:[a-fA-F0-9]{1,4}:){7}[a-fA-F0-9]{1,4}|(?:[a-fA-F0-9]{1,4}:){1,7}:|:(?::[a-fA-F0-9]{1,4}){1,7}|(?:[a-fA-F0-9]{1,4}:){1,6}:[a-fA-F0-9]{1,4}|(?:[a-fA-F0-9]{1,4}:){1,5}(?::[a-fA-F0-9]{1,4}){1,2}|(?:[a-fA-F0-9]{1,4}:){1,4}(?::[a-fA-F0-9]{1,4}){1,3}|(?:[a-fA-F0-9]{1,4}:){1,3}(?::[a-fA-F0-9]{1,4}){1,4}|(?:[a-fA-F0-9]{1,4}:){1,2}(?::[a-fA-F0-9]{1,4}){1,5}|[a-fA-F0-9]{1,4}:(?::[a-fA-F0-9]{1,4}){1,6})");

			std::string ipv4Format;
			ipv4Format += replaceOctet[0] ? replaceStr[0] : "$1";
			ipv4Format += ".";
			ipv4Format += replaceOctet[1] ? replaceStr[1] : "$2";
			ipv4Format += ".";
			ipv4Format += replaceOctet[2] ? replaceStr[2] : "$3";
			ipv4Format += ".";
			ipv4Format += replaceOctet[3] ? replaceStr[3] : "$4";

			std::string strippedText = textContent;
			if (replaceHost)
				strippedText = std::regex_replace(strippedText, hostRegex, hostReplaceStr);
			strippedText = std::regex_replace(strippedText, ipv4Regex, ipv4Format);
			if (replaceIpv6)
				strippedText = std::regex_replace(strippedText, ipv6Regex, ipv6ReplaceStr);

			if (strippedText == textContent)
			{
				previousTextStates.erase(docPointer);
				h.setStatus("Ready");
				QApplication::restoreOverrideCursor();
				nplx::messageBox("Strip Complete", "No IPs or Hostnames were found in this file!");
				QApplication::setOverrideCursor(Qt::WaitCursor);
				return;
			}
			h.sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(strippedText.c_str()));
			h.setStatus("Stripping Complete!");
		}
		catch (const std::exception& e)
		{
			h.setStatus("Stripping Failed!");
			nplx::messageBox("Regex Error", e.what(), true);
		}
	}

	void UndoLastStrip()
	{
		const nplx::Host& h = nplx::host();
		void* docPointer = reinterpret_cast<void*>(h.sci(SCI_GETDOCPOINTER));
		auto it = previousTextStates.find(docPointer);
		if (it != previousTextStates.end())
		{
			h.sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(it->second.c_str()));
			previousTextStates.erase(it);
			h.setStatus("Undo Successful!");
		}
		else
			nplx::messageBox("Cannot Undo", "There is no previous strip action to undo for this specific file!", true);
	}

	void OpenReplaceSettings()
	{
		QDialog dlg(QApplication::activeWindow());
		dlg.setWindowTitle(QStringLiteral("Replace Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* intro = new QLabel(QStringLiteral("Check the boxes below to choose which parts of the IP address or Hostname/URL "
			"get replaced and what you want to replaced with:"));
		intro->setWordWrap(true);
		layout->addWidget(intro);

		auto* grid = new QGridLayout;
		grid->addWidget(new QLabel(QStringLiteral("IPv4:")), 0, 0, 1, 4);
		QLineEdit* octEdit[4];
		QCheckBox* octChk[4];
		for (int i = 0; i < 4; ++i)
		{
			octEdit[i] = new QLineEdit(QString::fromStdString(replaceStr[i]));
			octChk[i] = new QCheckBox;
			octChk[i]->setChecked(replaceOctet[i]);
			octChk[i]->setToolTip(QStringLiteral("Replace octet %1").arg(i + 1));
			grid->addWidget(octEdit[i], 1, i);
			grid->addWidget(octChk[i], 2, i);
		}
		auto* ipv6Edit = new QLineEdit(QString::fromStdString(ipv6ReplaceStr));
		auto* ipv6Chk = new QCheckBox(QStringLiteral("Replace"));
		ipv6Chk->setChecked(replaceIpv6);
		auto* hostEdit = new QLineEdit(QString::fromStdString(hostReplaceStr));
		auto* hostChk = new QCheckBox(QStringLiteral("Replace"));
		hostChk->setChecked(replaceHost);
		grid->addWidget(new QLabel(QStringLiteral("IPv6:")), 3, 0, 1, 4);
		grid->addWidget(ipv6Edit, 4, 0, 1, 3);
		grid->addWidget(ipv6Chk, 4, 3);
		grid->addWidget(new QLabel(QStringLiteral("Host/URL:")), 5, 0, 1, 4);
		grid->addWidget(hostEdit, 6, 0, 1, 3);
		grid->addWidget(hostChk, 6, 3);
		layout->addLayout(grid);

		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		layout->addWidget(buttons);
		if (dlg.exec() != QDialog::Accepted)
			return;
		for (int i = 0; i < 4; ++i)
		{
			replaceOctet[i] = octChk[i]->isChecked();
			replaceStr[i] = octEdit[i]->text().toStdString();
		}
		replaceIpv6 = ipv6Chk->isChecked();
		replaceHost = hostChk->isChecked();
		ipv6ReplaceStr = ipv6Edit->text().toStdString();
		hostReplaceStr = hostEdit->text().toStdString();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Strip IPs and Hostnames");
			funcItem[0]._pFunc = StripIPsAndHostnames;
			nplx::setItemName(funcItem[1], "Undo Last Strip");
			funcItem[1]._pFunc = UndoLastStrip;
			nplx::setItemName(funcItem[2], "Replace Settings...");
			funcItem[2]._pFunc = OpenReplaceSettings;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppStripIpAndHost", funcItem, 3, notify, message)
