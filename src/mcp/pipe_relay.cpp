// SPDX-License-Identifier: Apache-2.0
#include "mcp/pipe_relay.h"

#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace lvd::mcp {

namespace {

core::Error ioError(std::string message) {
    return core::Error{core::ErrorCode::Io, std::move(message)};
}

// One connected local socket, read line by line.
class Channel {
public:
    ~Channel() { close(); }

    core::Result<void> connect(const std::string& address) {
#ifdef _WIN32
        const int n = MultiByteToWideChar(CP_UTF8, 0, address.data(), static_cast<int>(address.size()), nullptr, 0);
        std::wstring wide(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, address.data(), static_cast<int>(address.size()), wide.data(), n);
        for (int attempt = 0; attempt < 50; ++attempt) {
            m_pipe = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (m_pipe != INVALID_HANDLE_VALUE) return {};
            if (GetLastError() != ERROR_PIPE_BUSY) break;
            WaitNamedPipeW(wide.c_str(), 200);
        }
        return std::unexpected(ioError("cannot connect to lvdHarness at " + address + " (is the application running?)"));
#else
        m_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (m_fd < 0) return std::unexpected(ioError("cannot create a local socket"));
        sockaddr_un sa{};
        sa.sun_family = AF_UNIX;
        if (address.size() >= sizeof(sa.sun_path)) return std::unexpected(ioError("socket path too long"));
        std::memcpy(sa.sun_path, address.data(), address.size());
        if (::connect(m_fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0)
            return std::unexpected(ioError("cannot connect to lvdHarness at " + address + " (is the application running?)"));
        return {};
#endif
    }

    bool write(std::string_view data) {
        while (!data.empty()) {
#ifdef _WIN32
            DWORD done = 0;
            if (!WriteFile(m_pipe, data.data(), static_cast<DWORD>(data.size()), &done, nullptr)) return false;
#else
            const ssize_t done = ::write(m_fd, data.data(), data.size());
            if (done <= 0) {
                if (done < 0 && errno == EINTR) continue;
                return false;
            }
#endif
            data.remove_prefix(static_cast<std::size_t>(done));
        }
        return true;
    }

    // The next line without its end; false when the other side has gone.
    bool readLine(std::string& line) {
        for (;;) {
            if (const auto nl = m_buffer.find('\n'); nl != std::string::npos) {
                line = m_buffer.substr(0, nl);
                m_buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            }
            char chunk[65536];
#ifdef _WIN32
            DWORD got = 0;
            if (!ReadFile(m_pipe, chunk, sizeof chunk, &got, nullptr) || got == 0) return false;
#else
            const ssize_t got = ::read(m_fd, chunk, sizeof chunk);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
#endif
            m_buffer.append(chunk, static_cast<std::size_t>(got));
            if (m_buffer.size() > (std::size_t{64} << 20)) return false;  // no line that long
        }
    }

    void close() {
#ifdef _WIN32
        if (m_pipe != INVALID_HANDLE_VALUE) CloseHandle(m_pipe);
        m_pipe = INVALID_HANDLE_VALUE;
#else
        if (m_fd >= 0) ::close(m_fd);
        m_fd = -1;
#endif
    }

private:
#ifdef _WIN32
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
#else
    int m_fd = -1;
#endif
    std::string m_buffer;
};

}  // namespace

core::Result<void> relayStdio(const std::string& address, const std::string& token, std::istream& in, std::ostream& out) {
    Channel ch;
    if (auto r = ch.connect(address); !r) return r;
    std::string reply;
    if (!ch.write(token + "\n") || !ch.readLine(reply) || reply != "ok")
        return std::unexpected(ioError("lvdHarness refused the connection (wrong session token)"));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        if (!ch.write(line + "\n") || !ch.readLine(reply)) return std::unexpected(ioError("lvdHarness closed the connection"));
        if (!reply.empty()) {
            out << reply << '\n';
            out.flush();
        }
    }
    return {};
}

}  // namespace lvd::mcp
