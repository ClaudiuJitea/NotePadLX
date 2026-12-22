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
#include <map>
#include <functional>
#include "compat.h"

// HTTP response structure
struct HttpResponse {
    DWORD statusCode = 0;
    std::wstring body;
    bool success = false;
    std::wstring errorMessage;
};

// Deliberately metadata-only transport telemetry. It never contains an URL,
// request body, header, API key, or response payload.
enum class HttpTransportPhase {
    Connecting,
    Sending,
    AwaitingResponse,
    Receiving,
    Completed,
    Failed,
    ConnectionFailed,
};

// Simple HTTP client wrapper (NPLX: on QNetworkAccessManager, see HttpClient.cpp)
class HttpClient {
public:
    // Phase, HTTP status (if received), and WinHTTP error (if any).
    using TransportObserver = std::function<void(HttpTransportPhase, DWORD, DWORD)>;

    // The observer is scoped to the calling worker thread so concurrent plugin
    // requests cannot expose or overwrite another request's telemetry.
    static void setThreadTransportObserver(TransportObserver observer);
    // POST request with JSON body
    static HttpResponse post(
        const std::wstring& url,
        const std::wstring& body,
        const std::map<std::wstring, std::wstring>& headers,
        DWORD timeoutMs = 0,
        bool bypassProxy = false
    );
    
    // GET request
    static HttpResponse get(const std::wstring& url);
    
    // GET request with headers
    static HttpResponse get(
        const std::wstring& url,
        const std::map<std::wstring, std::wstring>& headers,
        DWORD timeoutMs = 0,
        bool bypassProxy = false
    );
    
    // Set timeout in milliseconds (default: 30000)
    static void setTimeout(DWORD timeoutMs) { _timeoutMs = timeoutMs; }
    
private:
    static constexpr DWORD DEFAULT_TIMEOUT_MS = 30000;
    static DWORD _timeoutMs;
    static thread_local TransportObserver _threadTransportObserver;
    static void notifyTransportPhase(HttpTransportPhase phase,
                                     DWORD statusCode = 0, DWORD winHttpError = 0);
    
    static std::wstring sanitizeUrl(const std::wstring& url);
    static HttpResponse send(const char* verb, const std::wstring& url, const std::string* body,
                             const std::map<std::wstring, std::wstring>& headers, DWORD timeoutMs,
                             bool bypassProxy);

    // Convert UTF-8 to wide string
    static std::wstring utf8ToWide(const std::string& utf8);
    
    // Convert wide string to UTF-8
    static std::string wideToUtf8(const std::wstring& wide);
};
