// NppFTP for NotePadLX: the encryption of the saved passwords. GPL v3 or later.
// The format of the original (DES in 64-bit cipher feedback mode, written as hexadecimal digits), so that a
// NppFTP.xml from Windows can be used. As there, it only hides the passwords from a quick look.

#pragma once

#include <QByteArray>

namespace nppftp
{
QByteArray encrypt(const QByteArray& key, const QByteArray& text); // -> hexadecimal digits
QByteArray decrypt(const QByteArray& key, const QByteArray& hex);
QByteArray defaultKey();
}
