// SPDX-License-Identifier: GPL-3.0-only
// Updates of an installed game (update.h).
#include "update.h"

#include "game_info.h"

#ifndef GAME_VERSION
#define GAME_VERSION ""
#endif
#ifndef GAME_UPDATE_REPO
#define GAME_UPDATE_REPO ""
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

namespace port::update {

namespace {
    std::atomic<State> g_state{State::Idle};
    std::atomic<int> g_percent{0};
    std::mutex g_lock;
    std::string g_version, g_address, g_sum;

    std::filesystem::path Folder() {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        return std::filesystem::path(path).parent_path();
    }
    std::filesystem::path Setup() {
        return Folder() / "_update" / "Setup.exe";
    }
    std::string Own() {
        const char *as = getenv("SATRECOMP_VERSION_AS"); // (to try an update)
        return as ? as : GAME_VERSION;
    }
    std::array<int, 3> Numbers(const std::string &version) {
        std::array<int, 3> n{};
        sscanf(version.c_str(), "%d.%d.%d", &n[0], &n[1], &n[2]);
        return n;
    }
    std::wstring Wide(const std::string &s) { // (addresses: plain letters)
        return std::wstring(s.begin(), s.end());
    }

    // Reads an https address, piece by piece: `piece` gets each, and how many bytes there are in all (0: not told)
    bool Get(const std::string &address, const std::function<bool(const char *, size_t, uint64_t)> &piece) {
        const std::wstring url = Wide(address);
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256] = {}, path[2048] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = 255;
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = 2047;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
            return false;
        }
        struct Handle {
            HINTERNET h;
            ~Handle() {
                if (h) {
                    WinHttpCloseHandle(h);
                }
            }
        };
        const Handle session{WinHttpOpen(L"saturn-recomp", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
        if (!session.h) {
            return false;
        }
        WinHttpSetTimeouts(session.h, 10000, 10000, 20000, 20000);
        const Handle connection{WinHttpConnect(session.h, host, parts.nPort, 0)};
        const Handle request{connection.h ? WinHttpOpenRequest(connection.h, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr};
        if (!request.h || !WinHttpSendRequest(request.h, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) {
            return false;
        }
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
        if (status != 200) {
            return false;
        }
        wchar_t length[32] = {};
        size = sizeof(length) - sizeof(wchar_t);
        const uint64_t all = WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, length, &size, nullptr) ? wcstoull(length, nullptr, 10) : 0;
        uint64_t had = 0;
        std::string buffer(1 << 16, '\0');
        for (;;) {
            DWORD got = 0;
            if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &got)) {
                return false;
            }
            if (!got) {
                return !all || had == all;
            }
            had += got;
            if (!piece(buffer.data(), got, all)) {
                return false;
            }
        }
    }

    // The text of `name` in GitHub's answer, from `at` on
    std::string Field(const std::string &json, const std::string &name, size_t at = 0) {
        at = json.find("\"" + name + "\"", at);
        if (at == std::string::npos || (at = json.find_first_not_of(" \t\r\n:", at + name.size() + 2)) == std::string::npos || json[at] != '"') {
            return "";
        }
        const size_t end = json.find('"', at + 1);
        return end == std::string::npos ? "" : json.substr(at + 1, end - at - 1);
    }

    void Looking() {
        std::string json;
        if (!Get("https://api.github.com/repos/" GAME_UPDATE_REPO "/releases/latest", [&](const char *data, size_t size, uint64_t) {
                json.append(data, size);
                return json.size() < (4u << 20);
            })) {
            g_state = State::Failed;
            return;
        }
        std::string version = Field(json, "tag_name");
        version.erase(0, version.find_first_of("0123456789"));
        // (the installer among the release's files: its own address and sum come after its name)
        const size_t file = json.find("-Setup.exe\"");
        const std::string sum = file == std::string::npos ? "" : Field(json, "digest", file), address = file == std::string::npos ? "" : Field(json, "browser_download_url", file);
        const std::string from = "https://github.com/" GAME_UPDATE_REPO "/releases/download/";
        if (version.empty() || Numbers(version) <= Numbers(Own())) {
            g_state = State::UpToDate;
            return;
        }
        if (sum.size() != 71 || sum.compare(0, 7, "sha256:") || address.compare(0, from.size(), from)) {
            g_state = State::Failed;
            return;
        }
        {
            std::lock_guard lock(g_lock);
            g_version = version;
            g_address = address;
            g_sum = sum.substr(7);
        }
        g_state = State::Found;
    }

    void Loading() {
        std::string address, sum;
        {
            std::lock_guard lock(g_lock);
            address = g_address;
            sum = g_sum;
        }
        std::error_code error;
        const std::filesystem::path setup = Setup(), part = setup.parent_path() / "Setup.part";
        std::filesystem::create_directories(setup.parent_path(), error);
        BCRYPT_ALG_HANDLE way = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        bool good = BCryptOpenAlgorithmProvider(&way, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 && BCryptCreateHash(way, &hash, nullptr, 0, nullptr, 0, 0) == 0;
        uint64_t had = 0;
        {
            std::ofstream out(part, std::ios::binary);
            good = good && out && Get(address, [&](const char *data, size_t size, uint64_t all) {
                       had += size;
                       g_percent = all ? static_cast<int>(had * 100 / all) : 0;
                       out.write(data, static_cast<std::streamsize>(size));
                       return out.good() && BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char *>(data)), static_cast<ULONG>(size), 0) == 0;
                   });
            out.close();
            good = good && !out.fail();
        }
        unsigned char made[32] = {};
        good = good && BCryptFinishHash(hash, made, sizeof(made), 0) == 0;
        if (hash) {
            BCryptDestroyHash(hash);
        }
        if (way) {
            BCryptCloseAlgorithmProvider(way, 0);
        }
        std::string text;
        for (const unsigned char byte : made) {
            char two[3];
            snprintf(two, sizeof(two), "%02x", byte);
            text += two;
        }
        if (good && text == sum) {
            std::filesystem::rename(part, setup, error);
            good = !error;
        } else {
            good = false;
            std::filesystem::remove(part, error);
        }
        g_state = good ? State::Ready : State::Failed;
    }
} // namespace

bool Possible() {
    static const bool possible = [] {
        std::error_code error;
        return *GAME_VERSION && *GAME_UPDATE_REPO && std::filesystem::exists(Folder() / "installed.txt", error);
    }();
    return possible;
}
void Look() {
    const State now = g_state;
    if (!Possible() || now == State::Looking || now == State::Loading || now == State::Ready) {
        return;
    }
    // (the last update's installer, no longer needed)
    std::error_code error;
    std::filesystem::remove(Setup(), error);
    std::filesystem::remove(Setup().parent_path(), error);
    g_state = State::Looking;
    std::thread(Looking).detach();
}
void Load() {
    if (g_state == State::Found) {
        g_percent = 0;
        g_state = State::Loading;
        std::thread(Loading).detach();
    }
}
bool Start() {
    if (g_state != State::Ready) {
        return false;
    }
    const std::wstring setup = Setup().wstring();
    std::wstring line = L"\"" + setup + L"\" /update \"" + Folder().wstring() + L"\"";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION made{};
    if (!CreateProcessW(setup.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, Folder().parent_path().c_str(), &start, &made)) {
        return false;
    }
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
    return true;
}
State Now() {
    return g_state;
}
std::string Version() {
    std::lock_guard lock(g_lock);
    return g_version;
}
std::string OwnVersion() {
    return Own();
}
int Percent() {
    return g_percent;
}

} // namespace port::update

#else

namespace port::update {
bool Possible() {
    return false;
}
void Look() {}
void Load() {}
bool Start() {
    return false;
}
State Now() {
    return State::Idle;
}
std::string Version() {
    return "";
}
std::string OwnVersion() {
    return "";
}
int Percent() {
    return 0;
}
} // namespace port::update

#endif
