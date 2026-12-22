// NppNetNote (NppDocShare) for NotePadLX - GPL v2 or later (see LICENSE)
//
// NPLX: in place of upstream's Network/Socket.* (WinSock, blocking, with read and write threads in PacketQueue.*):
// a QTcpSocket in the GUI thread. Upstream's packets (upstream/Packet.cpp) read themselves from a Socket with
// recieveDataComplete(); here the queue hands them one whole packet at a time (setFrame), so those reads never block.

#pragma once

#include <QPointer>
#include <QTcpSocket>

#include <cstring>
#include <string>

class Socket {
public:
	explicit Socket(QTcpSocket * tcp) : m_tcp(tcp) {
		m_address = tcp->peerAddress().toString().toStdString();
		if (m_address.rfind("::ffff:", 0) == 0)
			m_address = m_address.substr(7);
	}
	~Socket() {
		disconnect();
		if (m_tcp)
			m_tcp->deleteLater();
	}

	QTcpSocket * tcp() const { return m_tcp; }
	const char * getAddress() const { return m_address.c_str(); }

	bool disconnect() {
		if (m_tcp && m_tcp->state() != QAbstractSocket::UnconnectedState)
			m_tcp->disconnectFromHost();
		return true;
	}

	bool sendData(const char * data, int size) {
		if (!m_tcp || m_tcp->state() != QAbstractSocket::ConnectedState)
			return false;
		return m_tcp->write(data, size) == size;
	}

	// the bytes of one whole packet, read by recieveDataComplete
	void setFrame(std::string frame) {
		m_frame = std::move(frame);
		m_pos = 0;
	}
	int recieveDataComplete(char * buffer, int buffersize) {
		if (buffersize < 0 || m_pos + static_cast<size_t>(buffersize) > m_frame.size())
			return -1;
		std::memcpy(buffer, m_frame.data() + m_pos, static_cast<size_t>(buffersize));
		m_pos += static_cast<size_t>(buffersize);
		return buffersize;
	}

private:
	QPointer<QTcpSocket> m_tcp;
	std::string m_address;
	std::string m_frame;
	size_t m_pos = 0;
};
