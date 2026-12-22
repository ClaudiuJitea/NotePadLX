# NppCrypt for NotePadLX

A port of [nppcrypt](https://github.com/jeanpaulrichter/nppcrypt) 1.0.1.6 by Jean-Paul Richter (GPL-2.0-or-later):
encryption, decryption, hashing, random data and encoding conversion inside the editor.

## Menu

- **Encrypt** / **Decrypt**: the selection, with a header that records the options (easy mode: a password and the
  default encryption; advanced mode: cipher, key length, mode, encoding, salt, key derivation, IV and HMAC).
- **Hash**: md5, sha1/2/3, blake2, keccak, whirlpool, tiger, siphash and more, with HMAC or keys where the hash allows
  it; into the document or to the clipboard.
- **Random**: random bytes, optionally limited to digits, letters, alphanumerics, password characters or printable
  ASCII.
- **Convert**: the selection between ascii, hex (base16), base32 and base64.
- **Preferences**: nppcrypt files and HMAC key presets.

## nppcrypt files

Files with the extension set in the preferences (default `nppcrypt`) are decrypted when they are opened and encrypted
again every time they are saved; the editor keeps showing the plain text.

## Settings

`<plugins config dir>/nppcrypt.xml`, the same file and format as upstream, written when NotePadLX exits and after the
preferences dialog's OK.

## Third-party code

Crypto++ 8.0 (Boost Software License), tinyxml2 (zlib), crypt_blowfish (public domain), scrypt (BSD-2-Clause) and
the Keccak reference code (CC0), all bundled with upstream.
