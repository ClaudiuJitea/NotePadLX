// This file is part of Notepad++ project
// Copyright (C)2025 Don HO <don.h@free.fr>

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#pragma once

#include <string>

// Secure storage for sensitive data.
// NPLX: the Secret Service (GNOME Keyring, KWallet...) through libsecret, loaded at run time, instead of DPAPI files;
//       without libsecret or a running service, or with NPPAI_SECURE_STORAGE_ROOT set (tests), one file per key,
//       readable only by the user. There is no legacy roaming storage on Linux.
class SecureStorage {
public:
  // NPLX: where the fallback key files go (<plugins config>/NppAIAssistant/keys)
  static void setFallbackDirectory(const std::wstring &directory);

  // Save an API key securely; an empty value deletes it. Returns true on success
  static bool saveApiKey(const std::wstring &keyName,
                         const std::wstring &value);

  // Load an API key. Returns empty string if not found or on error
  static std::wstring loadApiKey(const std::wstring &keyName);

  // Delete a stored API key (idempotent)
  static bool deleteApiKey(const std::wstring &keyName);

  // Check if an API key exists
  static bool hasApiKey(const std::wstring &keyName);

  // The fallback storage directory ("" when the Secret Service is used)
  static std::wstring getStoragePath();

  // Upstream reads the old roaming DPAPI files; there are none on Linux.
  static std::wstring loadLegacyValue(const std::wstring &keyName);
};
