// NppNetNote (NppDocShare) for NotePadLX
// Copyright (C)2008 Harry <harrybharry@users.sourceforge.net>
// This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any
// later version. See LICENSE.
//
// NPLX: NppNetNote 0.1 for NotePadLX (Linux). Upstream's conflict resolution (upstream/DocView.*), its packets
// (upstream/Packet.*, file names and chat as UTF-16 on the network so a Windows Notepad++ can be the other side) and
// MD5 are kept. NppDocShare.cpp is rewritten on the plugin kit and Qt, with the same protocol and steps:
//  - the network: QTcpServer / QTcpSocket in the GUI thread in place of WinSock and the read/write threads of
//    PacketQueue.*; a packet is handled once all its bytes are in (Socket.h).
//  - the shared document is edited through a hidden Scintilla view (NPPM_CREATESCINTILLAHANDLE) holding it, as
//    upstream does; local changes are read from the editor views that show it (NotePadLX does not forward the
//    notifications of a plugin's own view), the changes of the other side being skipped.
//  - the panel: upstream's dock dialog (address, port, Connect, Serve, Disconnect, status, chat, connected peers).

#include <QAbstractSocket>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>

#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "Socket.h"
#include "upstream/DocView.h"
#include "upstream/Packet.h"

namespace
{
	using nplx::host;

	// ---- the packet queue (upstream PacketQueue, without its threads)
	// upstream flushes the outgoing queue as soon as it holds more than _outgoingLimit (0) packets, so packets go out
	// at once; "hold" (a debugging aid of upstream) keeps them back
	class PacketQueue : public QObject
	{
	public:
		PacketQueue(Socket* client, std::function<void(PacketQueue*)> onPacket, std::function<void(PacketQueue*)> onError)
			: m_client(client)
			, m_onPacket(std::move(onPacket))
			, m_onError(std::move(onError))
		{
			QTcpSocket* tcp = client->tcp();
			connect(tcp, &QTcpSocket::readyRead, this, &PacketQueue::readAvailable);
			connect(tcp, &QTcpSocket::disconnected, this, [this] { QTimer::singleShot(0, this, [this] { m_onError(this); }); });
			connect(tcp, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
				if (!m_failed)
				{
					m_failed = true;
					QTimer::singleShot(0, this, [this] { m_onError(this); });
				}
			});
			if (tcp->bytesAvailable())
				QTimer::singleShot(0, this, &PacketQueue::readAvailable);
		}
		~PacketQueue() override
		{
			for (Packet* p : m_outgoing)
				p->release();
			for (Packet* p : m_incoming)
				p->release();
		}

		void addPacket(Packet* p)
		{
			p->reference();
			m_outgoing.push_back(p);
			if (!m_hold)
				flush();
		}
		bool hasPacket() const { return !m_incoming.empty(); }
		Packet* getPacket()
		{
			if (m_incoming.empty())
				return nullptr;
			Packet* p = m_incoming.front();
			m_incoming.pop_front();
			return p;
		}
		void setHold(bool hold)
		{
			m_hold = hold;
			if (!hold)
				flush();
		}
		void step()
		{
			if (m_outgoing.empty())
				return;
			Packet* p = m_outgoing.front();
			m_outgoing.pop_front();
			const bool ok = Packet::sendPacketToNetwork(m_client, p);
			p->release();
			if (!ok)
				m_client->disconnect();
		}
		Socket* getClient() const { return m_client; }

	private:
		void flush()
		{
			while (!m_outgoing.empty())
			{
				Packet* p = m_outgoing.front();
				m_outgoing.pop_front();
				const bool ok = Packet::sendPacketToNetwork(m_client, p);
				p->release();
				if (!ok)
				{
					m_client->disconnect();
					break;
				}
			}
		}

		// upstream's PacketHeader: "NDS", int type, unsigned size (packed, 11 bytes), then size bytes
		void readAvailable()
		{
			if (!m_client->tcp())
				return;
			m_buffer += m_client->tcp()->readAll().toStdString();
			constexpr size_t header = 3 + 4 + 4;
			bool any = false;
			while (m_buffer.size() >= header)
			{
				if (m_buffer.compare(0, 3, "NDS") != 0)
				{
					fail();
					return;
				}
				unsigned int size = 0;
				std::memcpy(&size, m_buffer.data() + 7, 4);
				if (size > 256u * 1024 * 1024)
				{
					fail();
					return;
				}
				if (m_buffer.size() < header + size)
					break;
				m_client->setFrame(m_buffer.substr(0, header + size));
				m_buffer.erase(0, header + size);
				Packet* p = Packet::retrievePacketFromNetwork(m_client);
				if (!p)
				{
					fail();
					return;
				}
				m_incoming.push_back(p);
				any = true;
			}
			if (any)
				m_onPacket(this);
		}
		void fail()
		{
			m_buffer.clear();
			m_client->disconnect();
			if (!m_failed)
			{
				m_failed = true;
				QTimer::singleShot(0, this, [this] { m_onError(this); });
			}
		}

		Socket* m_client;
		std::function<void(PacketQueue*)> m_onPacket, m_onError;
		std::deque<Packet*> m_outgoing, m_incoming;
		std::string m_buffer;
		bool m_hold = false;
		bool m_failed = false;
	};

	// ---- state (upstream NppDocShare.h)
	constexpr int MAX_CLIENT = 10;
	constexpr int kIndicators = 2; // the local changes, and the other side's
	int baseIndicator = -1;
	NppHandle hScint = nullptr;
	bool waitingForConnection = false;
	bool connected = false;
	bool serving = false;
	UINT_PTR shareBufferID = 0;
	sptr_t shareDoc = 0;
	bool applyingExternal = false; // the other side's change is being written: not a local change

	class Slot
	{
	public:
		int getSlot()
		{
			for (int i = 0; i < MAX_CLIENT; ++i)
				if (!taken[i])
				{
					taken[i] = true;
					return i;
				}
			return -1;
		}
		bool hasSlot() const
		{
			for (bool t : taken)
				if (!t)
					return true;
			return false;
		}
		void freeSlot(int i)
		{
			if (i >= 0 && i < MAX_CLIENT)
				taken[i] = false;
		}

	private:
		bool taken[MAX_CLIENT] = {};
	} SlotManager;

	struct ExternalInfo
	{
		Socket* client = nullptr;
		int token = 999;
		DocView* view = nullptr;
		PacketQueue* queue = nullptr;
		int acceptedPackets = 0;
		int slotValue = -1;
	};
	std::vector<ExternalInfo*> vExternalInfo;
	constexpr size_t INVALID_CLIENT_INDEX = 0x8000;
	int localToken = 0;

	QPointer<QTcpServer> g_server;
	QPointer<QTcpSocket> g_connecting;

	LRESULT execute(UINT msg, WPARAM w = 0, LPARAM l = 0) { return hScint ? host().sciOn(hScint, msg, w, l) : 0; }
	void err(const QString& text) { nplx::messageBox("NppNetNote Error", text.toStdString(), true); }

	// ---- the panel
	class Panel;
	QPointer<Panel> g_panel;
	FuncItem funcItems[3];
	bool dialogShown = false;

	class ChatEdit : public QPlainTextEdit
	{
	public:
		std::function<void()> onSend;

	protected:
		// Enter sends, Ctrl+Enter is a new line (upstream ChatEditProc)
		void keyPressEvent(QKeyEvent* e) override
		{
			if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !(e->modifiers() & Qt::ControlModifier))
			{
				if (onSend)
					onSend();
				return;
			}
			if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter))
			{
				insertPlainText(QStringLiteral("\n"));
				return;
			}
			QPlainTextEdit::keyPressEvent(e);
		}
	};

	void connectTo(const QString& hostname, unsigned port);
	void serve(unsigned port);
	void disconnectShare();
	void sendChatMessage(const std::wstring& text);
	void sendHashPacket(bool request);

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("NppNetNotePanel"));
			auto* v = new QVBoxLayout(this);
			auto* form = new QFormLayout;
			address = new QLineEdit(QStringLiteral("localhost"));
			address->setObjectName(QStringLiteral("address"));
			port = new QSpinBox;
			port->setObjectName(QStringLiteral("port"));
			port->setRange(0, 65535);
			port->setValue(20081);
			form->addRow(QStringLiteral("Address:"), address);
			form->addRow(QStringLiteral("Port:"), port);
			v->addLayout(form);
			auto* row = new QHBoxLayout;
			connectBtn = new QPushButton(QStringLiteral("Connect"));
			connectBtn->setObjectName(QStringLiteral("connect"));
			serveBtn = new QPushButton(QStringLiteral("Serve"));
			serveBtn->setObjectName(QStringLiteral("serve"));
			row->addWidget(connectBtn);
			row->addWidget(serveBtn);
			v->addLayout(row);
			disconnectBtn = new QPushButton(QStringLiteral("Disconnect"));
			disconnectBtn->setObjectName(QStringLiteral("disconnect"));
			disconnectBtn->setEnabled(false);
			v->addWidget(disconnectBtn);
			auto* st = new QFormLayout;
			status = new QLineEdit(QStringLiteral("Disconnected"));
			status->setObjectName(QStringLiteral("status"));
			status->setReadOnly(true);
			st->addRow(QStringLiteral("Status:"), status);
			v->addLayout(st);
			v->addWidget(new QLabel(QStringLiteral("Messages:")));
			history = new QPlainTextEdit;
			history->setObjectName(QStringLiteral("history"));
			history->setReadOnly(true);
			v->addWidget(history, 1);
			message = new ChatEdit;
			message->setObjectName(QStringLiteral("message"));
			message->setMaximumHeight(60);
			message->setEnabled(false);
			v->addWidget(message);
			sendBtn = new QPushButton(QStringLiteral("Send"));
			sendBtn->setObjectName(QStringLiteral("send"));
			sendBtn->setEnabled(false);
			auto* sendRow = new QHBoxLayout;
			sendRow->addStretch();
			sendRow->addWidget(sendBtn);
			v->addLayout(sendRow);
			v->addWidget(new QLabel(QStringLiteral("Connected with:")));
			clients = new QListWidget;
			clients->setObjectName(QStringLiteral("clients"));
			clients->setMaximumHeight(70);
			clients->setSelectionMode(QAbstractItemView::NoSelection);
			v->addWidget(clients);

			QObject::connect(connectBtn, &QPushButton::clicked, this, [this] { connectTo(address->text().trimmed(), static_cast<unsigned>(port->value())); });
			QObject::connect(serveBtn, &QPushButton::clicked, this, [this] { serve(static_cast<unsigned>(port->value())); });
			QObject::connect(disconnectBtn, &QPushButton::clicked, this, [] { disconnectShare(); });
			auto send = [this] {
				if (!connected)
					return;
				const QString text = message->toPlainText();
				if (text.isEmpty())
					return;
				chat(false, text);
				sendChatMessage(text.toStdWString());
				message->clear();
			};
			QObject::connect(sendBtn, &QPushButton::clicked, this, send);
			message->onSend = send;
		}

		void setConnecting()
		{
			serveBtn->setEnabled(false);
			connectBtn->setEnabled(false);
			disconnectBtn->setEnabled(true);
		}
		void setConnected(bool on)
		{
			serveBtn->setEnabled(!on);
			connectBtn->setEnabled(!on);
			sendBtn->setEnabled(on);
			message->setEnabled(on);
			disconnectBtn->setEnabled(on);
		}
		void chat(bool incoming, const QString& text)
		{
			history->appendPlainText((incoming ? QStringLiteral(">> ") : QStringLiteral("<< ")) + text);
		}
		void setStatus(const QString& text) { status->setText(text); }
		void clientStatus(bool added, const QString& name)
		{
			if (added)
				clients->addItem(name);
			else
				for (QListWidgetItem* it : clients->findItems(name, Qt::MatchExactly))
				{
					delete it;
					break;
				}
		}

		QLineEdit *address, *status;
		QSpinBox* port;
		QPushButton *connectBtn, *serveBtn, *disconnectBtn, *sendBtn;
		QPlainTextEdit* history;
		ChatEdit* message;
		QListWidget* clients;
	};

	void setStatus(const QString& s)
	{
		if (g_panel)
			g_panel->setStatus(s);
	}

	// ---- Scintilla helpers (upstream addText, deleteText, indicators)
	int externalIndicator(int slot)
	{
		Q_UNUSED(slot);
		return baseIndicator + 1; // NPLX: one indicator for the other side (the plugin range of indicators is small)
	}

	void addIndicator(int indicator, int colour)
	{
		if (indicator < 0)
			return;
		for (NppHandle v : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle, hScint })
		{
			host().sciOn(v, SCI_INDICSETSTYLE, indicator, INDIC_ROUNDBOX);
			host().sciOn(v, SCI_INDICSETALPHA, indicator, 40);
			host().sciOn(v, SCI_INDICSETUNDER, indicator, true);
			host().sciOn(v, SCI_INDICSETFORE, indicator, colour);
		}
	}

	void clearIndicators(int position, int length)
	{
		if (baseIndicator < 0)
			return;
		for (int i = 0; i < kIndicators; ++i)
		{
			execute(SCI_SETINDICATORCURRENT, baseIndicator + i);
			execute(SCI_INDICATORCLEARRANGE, position, length);
		}
	}

	void addText(const char* text, int position, int length, int indicator)
	{
		applyingExternal = true;
		execute(SCI_SETTARGETSTART, position);
		execute(SCI_SETTARGETEND, position);
		execute(SCI_REPLACETARGET, length, reinterpret_cast<LPARAM>(text));
		clearIndicators(position, length);
		if (indicator >= 0)
		{
			execute(SCI_SETINDICATORCURRENT, indicator);
			execute(SCI_INDICATORFILLRANGE, position, length);
		}
		applyingExternal = false;
	}

	void deleteText(int position, int length)
	{
		applyingExternal = true;
		execute(SCI_SETTARGETSTART, position);
		execute(SCI_SETTARGETEND, position + length);
		execute(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
		applyingExternal = false;
	}

	void attachScintillaDoc(bool newDocument)
	{
		if (newDocument)
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		const sptr_t doc = static_cast<sptr_t>(host().sci(SCI_GETDOCPOINTER));
		execute(SCI_SETDOCPOINTER, 0, doc);
		shareDoc = doc;
		shareBufferID = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
	}

	void detachScintillaDoc()
	{
		execute(SCI_SETDOCPOINTER, 0, 0);
		shareDoc = 0;
		shareBufferID = 0;
	}

	// ---- outgoing packets
	void sendPacket(Packet* p)
	{
		for (ExternalInfo* info : vExternalInfo)
		{
			if (p->getType() == PacketInsert || p->getType() == PacketDelete)
				static_cast<TextPacket*>(p)->setTimestamp(info->view->getTimestamp());
			info->queue->addPacket(p);
		}
	}

	void localInsertion(const char* text, int position, int length)
	{
		// split any indicator by removing it from the inserted text (Scintilla expands it), then mark it as local
		clearIndicators(position, length);
		execute(SCI_SETINDICATORCURRENT, baseIndicator);
		execute(SCI_INDICATORFILLRANGE, position, length);
		auto* pkt = new TextPacket(PacketInsert);
		pkt->setText(text, length);
		pkt->setPosition(position);
		sendPacket(pkt);
		pkt->release();
		for (ExternalInfo* info : vExternalInfo)
			if (!info->view->localInsertion(position, length))
			{
				err(QStringLiteral("Error handling local change to buffer, closing the connection"));
				info->client->disconnect();
			}
	}

	void localDeletion(int position, int length)
	{
		auto* pkt = new TextPacket(PacketDelete);
		pkt->setText(nullptr, length);
		pkt->setPosition(position);
		sendPacket(pkt);
		pkt->release();
		for (ExternalInfo* info : vExternalInfo)
			if (!info->view->localDeletion(position, length))
			{
				err(QStringLiteral("Error handling local change to buffer, closing the connection"));
				info->client->disconnect();
			}
	}

	std::string documentText()
	{
		const auto len = static_cast<size_t>(execute(SCI_GETTEXTLENGTH));
		std::string text(len + 1, '\0');
		execute(SCI_GETTEXT, len + 1, reinterpret_cast<LPARAM>(text.data()));
		text.resize(len);
		return text;
	}

	void sendDownloadData(ExternalInfo* info)
	{
		auto* pfile = new FilePacket();
		auto* pdld = new TextPacket(PacketDownload);
		pdld->setPosition(0);
		char name[1024] = {};
		host().npp(NPPM_GETFILENAME_UTF8, sizeof(name), reinterpret_cast<LPARAM>(name));
		const std::wstring wname = QString::fromUtf8(name).toStdWString();
		pfile->setName(wname.c_str(), static_cast<int>(wname.size()));
		pfile->setInfo(static_cast<int>(host().npp(NPPM_GETBUFFERLANGTYPE, shareBufferID, 0)), static_cast<int>(host().npp(NPPM_GETBUFFERENCODING, shareBufferID, 0)),
			static_cast<int>(host().npp(NPPM_GETBUFFERFORMAT, shareBufferID, 0)));
		const std::string text = documentText();
		pdld->setText(text.c_str(), static_cast<unsigned>(text.size()));
		info->queue->addPacket(pfile);
		info->queue->addPacket(pdld);
		pfile->release();
		pdld->release();
	}

	void sendTokenData(ExternalInfo* info)
	{
		auto* ptoken = new TokenPacket();
		const int tokenValue = static_cast<int>(vExternalInfo.size()) + 1;
		ptoken->setPrecedenceValue(tokenValue);
		if (info->token == -1)
		{
			info->token = tokenValue;
			info->view->setExternalPrecedence(tokenValue);
		}
		info->queue->addPacket(ptoken);
		ptoken->release();
	}

	void sendVersionData(ExternalInfo* info)
	{
		auto* pversion = new VersionPacket();
		info->queue->addPacket(pversion);
		pversion->release();
	}

	void sendChatMessage(const std::wstring& text)
	{
		auto* cp = new ChatPacket();
		cp->setText(text.c_str(), static_cast<int>(text.size()));
		sendPacket(cp);
		cp->release();
	}

	void sendHashPacket(bool request)
	{
		auto* hpkt = new HashPacket();
		if (!request)
		{
			std::string text = documentText();
			hpkt->generateDigest(reinterpret_cast<unsigned char*>(text.data()), static_cast<int>(text.size()));
		}
		sendPacket(hpkt);
		hpkt->release();
	}

	// ---- incoming packets (upstream performPacket)
	size_t findIndexBySocket(Socket* sock)
	{
		for (size_t i = 0; i < vExternalInfo.size(); ++i)
			if (vExternalInfo[i]->client == sock)
				return i;
		return INVALID_CLIENT_INDEX;
	}

	void performPacket(Socket* sock, Packet* packet)
	{
		const size_t index = findIndexBySocket(sock);
		if (index == INVALID_CLIENT_INDEX)
			return;
		ExternalInfo* pInfo = vExternalInfo[index];
		DocView* pView = pInfo->view;
		if ((pInfo->acceptedPackets & packet->getType()) == 0)
		{
			err(QStringLiteral("Invalid packet received, closing the connection"));
			pInfo->client->disconnect();
			return;
		}
		switch (packet->getType())
		{
			case PacketInitial:
				if (!static_cast<VersionPacket*>(packet)->matchDefaultVersion())
				{
					err(QStringLiteral("Version mismatch with peer"));
					pInfo->client->disconnect();
				}
				pInfo->acceptedPackets = serving ? PacketSession : PacketToken;
				return;
			case PacketToken:
				if (localToken == -1)
				{
					localToken = static_cast<TokenPacket*>(packet)->getPrecedenceValue();
					pView->setLocalPrecedence(localToken);
					pView->setExternalPrecedence(0); // the server is zero
				}
				else
				{
					err(QStringLiteral("Request to set token but not allowed: token != -1"));
					pInfo->client->disconnect();
				}
				pInfo->acceptedPackets = PacketFile;
				return;
			case PacketFile:
			{
				auto* filePacket = static_cast<FilePacket*>(packet);
				const std::wstring name(filePacket->getName() ? filePacket->getName() : L"", static_cast<size_t>(filePacket->getLength()));
				if (!name.empty())
					host().npp(NPPM_SETUNTITLEDNAME, shareBufferID, reinterpret_cast<LPARAM>(name.c_str()));
				host().npp(NPPM_SETBUFFERLANGTYPE, shareBufferID, filePacket->getLangType());
				host().npp(NPPM_SETBUFFERENCODING, shareBufferID, filePacket->getEncoding());
				host().npp(NPPM_SETBUFFERFORMAT, shareBufferID, filePacket->getFormat());
				host().npp(NPPM_MAKECURRENTBUFFERDIRTY, 0, 0);
				pInfo->acceptedPackets = PacketDownload;
				return;
			}
			case PacketDownload:
			{
				auto* textPacket = static_cast<TextPacket*>(packet);
				addText(textPacket->getText() ? textPacket->getText() : "", static_cast<int>(textPacket->getPosition()), static_cast<int>(textPacket->getLength()), -1);
				pView->setInitialData(static_cast<int>(textPacket->getLength()));
				pInfo->acceptedPackets = PacketSession;
				return;
			}
			case PacketChat:
			{
				auto* cp = static_cast<ChatPacket*>(packet);
				if (g_panel && cp->getText())
					g_panel->chat(true, QString::fromWCharArray(cp->getText(), cp->getLength()).section(QChar(0), 0, 0));
				return;
			}
			case PacketHash:
			{
				// for debugging, as upstream
				auto* hpkt = static_cast<HashPacket*>(packet);
				if (hpkt->isRequest())
					sendHashPacket(false);
				else
				{
					HashPacket mine;
					std::string text = documentText();
					mine.generateDigest(reinterpret_cast<unsigned char*>(text.data()), static_cast<int>(text.size()));
					err(std::memcmp(mine.getHash(), hpkt->getHash(), hashSize) == 0 ? QStringLiteral("same") : QStringLiteral("different"));
				}
				return;
			}
			case PacketSync:
				pView->clearUntillTimestamp(static_cast<SyncPacket*>(packet)->getTimestamp());
				return;
			case PacketInsert:
			case PacketDelete: break;
			default:
				err(QStringLiteral("Received unknown packet!"));
				pInfo->client->disconnect();
				return;
		}

		auto* textPacket = static_cast<TextPacket*>(packet);
		DocEvent externalEvent{};
		externalEvent.isInsert = packet->getType() == PacketInsert;
		externalEvent.length = static_cast<int>(textPacket->getLength());
		externalEvent.position = static_cast<int>(textPacket->getPosition());
		externalEvent.performRange = nullptr;
		if (!pView->performExternalEvent(&externalEvent))
		{
			err(QStringLiteral("There was an error performing an external operation, closing the connection"));
			pInfo->client->disconnect();
			return;
		}
		if (externalEvent.isInsert)
			addText(textPacket->getText(), externalEvent.performRange->splitOffset, externalEvent.performRange->len, externalIndicator(pInfo->slotValue));
		else
		{
			// deletions can fragment
			int resPosition = 0;
			for (DocRange* delRange = externalEvent.performRange; delRange; delRange = delRange->nextRange)
			{
				resPosition += delRange->splitOffset;
				if (delRange->len > 0)
					deleteText(resPosition, delRange->len);
			}
		}
		delete externalEvent.performRange;
		// acknowledge the other side's text packet
		auto* psync = new SyncPacket();
		psync->setTimestamp(textPacket->getTimestamp());
		pInfo->queue->addPacket(psync);
		psync->release();
	}

	void handleQueue(PacketQueue* source)
	{
		Socket* sock = source->getClient();
		while (source->hasPacket())
		{
			Packet* p = source->getPacket();
			performPacket(sock, p);
			p->release();
		}
	}

	// ---- connection events
	void onDisconnect(Socket* sock);

	void connecting()
	{
		waitingForConnection = true;
		if (g_panel)
			g_panel->setConnecting();
		setStatus(serving ? QStringLiteral("Listening...") : QStringLiteral("Connecting..."));
	}

	void onConnect(Socket* sock)
	{
		waitingForConnection = false;
		connected = true;
		if (g_panel)
			g_panel->setConnected(true);
		setStatus(QStringLiteral("Connected"));
		if (vExternalInfo.empty())
		{
			attachScintillaDoc(!serving); // a client gets a new document
			localToken = serving ? 0 : -1;
		}
		auto* pei = new ExternalInfo();
		pei->client = sock;
		pei->view = new DocView();
		pei->queue = new PacketQueue(sock, handleQueue, [](PacketQueue* q) {
			setStatus(QStringLiteral("Disconnected"));
			onDisconnect(q->getClient());
		});
		pei->token = serving ? -1 : 0;
		pei->acceptedPackets = PacketInitial;
		pei->slotValue = SlotManager.getSlot();
		vExternalInfo.push_back(pei);
		addIndicator(externalIndicator(pei->slotValue), 0x00ff00);
		if (g_panel)
			g_panel->clientStatus(true, QString::fromUtf8(sock->getAddress()));
		sendVersionData(pei);
		if (serving)
		{
			sendTokenData(pei);
			sendDownloadData(pei);
			pei->view->setInitialData(static_cast<int>(execute(SCI_GETTEXTLENGTH)));
		}
	}

	void onDisconnect(Socket* sock)
	{
		const size_t index = sock ? findIndexBySocket(sock) : INVALID_CLIENT_INDEX;
		if (index != INVALID_CLIENT_INDEX)
		{
			ExternalInfo* pInfo = vExternalInfo[index];
			vExternalInfo.erase(vExternalInfo.begin() + static_cast<long>(index));
			if (g_panel)
				g_panel->clientStatus(false, QString::fromUtf8(sock->getAddress()));
			SlotManager.freeSlot(pInfo->slotValue);
			delete pInfo->view;
			pInfo->queue->deleteLater();
			pInfo->client->disconnect();
			auto* client = pInfo->client;
			QTimer::singleShot(0, [client] { delete client; });
			delete pInfo;
		}
		waitingForConnection = false;
		if (vExternalInfo.empty())
		{
			if (connected)
				detachScintillaDoc();
			connected = false;
			serving = false;
			if (g_panel)
				g_panel->setConnected(false);
		}
	}

	void connectTo(const QString& hostname, unsigned port)
	{
		if (waitingForConnection || connected)
			return;
		serving = false;
		connecting();
		auto* tcp = new QTcpSocket();
		g_connecting = tcp;
		QObject::connect(tcp, &QTcpSocket::connected, tcp, [tcp] {
			g_connecting = nullptr;
			QObject::disconnect(tcp, nullptr, tcp, nullptr);
			onConnect(new Socket(tcp));
		});
		QObject::connect(tcp, &QTcpSocket::errorOccurred, tcp, [tcp](QAbstractSocket::SocketError) {
			if (g_connecting != tcp)
				return;
			g_connecting = nullptr;
			setStatus(QStringLiteral("Unable to connect to server"));
			tcp->deleteLater();
			onDisconnect(nullptr);
		});
		tcp->connectToHost(hostname, static_cast<quint16>(port));
	}

	void serve(unsigned port)
	{
		if (waitingForConnection || connected)
			return;
		serving = true;
		connecting();
		auto* server = new QTcpServer();
		if (!server->listen(QHostAddress::Any, static_cast<quint16>(port)))
		{
			delete server;
			err(QStringLiteral("Could not start the server,\nis there already one running on this port?"));
			serving = false;
			onDisconnect(nullptr);
			return;
		}
		g_server = server;
		// upstream accepts one client, then stops listening
		QObject::connect(server, &QTcpServer::newConnection, server, [server] {
			QTcpSocket* tcp = server->nextPendingConnection();
			server->close();
			server->deleteLater();
			if (!tcp)
			{
				setStatus(QStringLiteral("Unable to listen for client"));
				onDisconnect(nullptr);
				return;
			}
			tcp->setParent(nullptr);
			onConnect(new Socket(tcp));
		});
	}

	void disconnectShare()
	{
		if (waitingForConnection)
		{
			if (g_server)
			{
				g_server->close();
				g_server->deleteLater();
			}
			if (g_connecting)
			{
				QTcpSocket* tcp = g_connecting;
				g_connecting = nullptr;
				tcp->abort();
				tcp->deleteLater();
			}
			setStatus(QStringLiteral("Disconnected"));
			serving = false;
			onDisconnect(nullptr);
		}
		else
		{
			const auto clients = vExternalInfo;
			for (ExternalInfo* info : clients)
				info->client->disconnect();
		}
	}

	// ---- plugin setup
	void initializePlugin()
	{
		if (hScint)
			return;
		int first = 0;
		if (host().npp(NPPM_ALLOCATEINDICATOR, kIndicators, reinterpret_cast<LPARAM>(&first)) && first > 0)
			baseIndicator = first;
		hScint = reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, 0));
		addIndicator(baseIndicator, 0xff0000);
		// the local changes are read from the editor views: their insertions, and deletions before they happen
		host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_BEFOREDELETE);
	}

	void showDialog()
	{
		initializePlugin();
		static DockedWidgetData dock;
		if (!g_panel)
		{
			g_panel = new Panel();
			dock.hClient = g_panel.data();
			dock.pszName = "NppNetNote";
			dock.dlgID = 0;
			dock.uMask = DWS_DF_CONT_RIGHT;
			dock.pszModuleName = "NppNetNote.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
			dialogShown = false;
		}
		dialogShown = !dialogShown;
		host().npp(dialogShown ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(funcItems[0], dialogShown);
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Share a document with another Notepad++ / NotePadLX over the network and edit it together.\nUse Serve to share the current document, or Connect to open the one shared by the other side (a new document).\nOnly one other side at a time. Default port 20081.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[0], "Show Dialog");
			funcItems[0]._pFunc = showDialog;
			nplx::setItemName(funcItems[1], "");
			funcItems[1]._pFunc = nullptr;
			nplx::setItemName(funcItems[2], "About");
			funcItems[2]._pFunc = about;
		}
	} init;

	void onNotify(SCNotification* n)
	{
		const NppData& d = host().data();
		const void* from = n->nmhdr.hwndFrom;
		if (from == d._nppHandle)
		{
			switch (n->nmhdr.code)
			{
				// NPLX: initializePlugin() runs when the dialog is first shown, not at start-up: the indicators it
				// takes are few (12 shared by every plugin), so a plugin that is not used keeps none
				case NPPN_FILECLOSED:
					if (connected && static_cast<UINT_PTR>(n->nmhdr.idFrom) == shareBufferID)
						disconnectShare();
					break;
				case NPPN_SHUTDOWN:
					disconnectShare();
					break;
				default: break;
			}
			return;
		}
		if (n->nmhdr.code != SCN_MODIFIED || !connected || applyingExternal || !shareDoc)
			return;
		// a change of the shared document, seen once: from the main view showing it, else from the second
		if (from != d._scintillaMainHandle && from != d._scintillaSecondHandle)
			return;
		const NppHandle view = const_cast<void*>(from);
		if (static_cast<sptr_t>(host().sciOn(view, SCI_GETDOCPOINTER)) != shareDoc)
			return;
		if (from == d._scintillaSecondHandle && static_cast<sptr_t>(host().sciOn(d._scintillaMainHandle, SCI_GETDOCPOINTER)) == shareDoc)
			return;
		if (n->modificationType & SC_MOD_INSERTTEXT)
			localInsertion(n->text, static_cast<int>(n->position), static_cast<int>(n->length));
		else if (n->modificationType & SC_MOD_BEFOREDELETE)
			localDeletion(static_cast<int>(n->position), static_cast<int>(n->length));
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppNetNote", funcItems, 3, onNotify, onMessage)
