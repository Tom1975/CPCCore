#include "stdafx.h"
#include "HostNetwork.h"

#ifdef CPCCORE_NO_HOST_NETWORK

// No host network (bare metal, Circle : no sockets) : every socket fails to open, every lookup and download fails.
// The M4 Board answers its network commands with an error, as a card without WiFi.

HostNetwork::HostNetwork() {}
HostNetwork::~HostNetwork() {}
HostNetwork::Socket HostNetwork::OpenTcp() { return kNoSocket; }
void HostNetwork::Close(Socket /*socket*/) {}
bool HostNetwork::Connect(Socket /*socket*/, uint32_t /*ip*/, uint16_t /*port*/) { return false; }
HostNetwork::Progress HostNetwork::ConnectProgress(Socket /*socket*/) { return Progress::Failed; }
int HostNetwork::Send(Socket /*socket*/, const unsigned char* /*data*/, int /*size*/) { return kError; }
int HostNetwork::Receive(Socket /*socket*/, unsigned char* /*data*/, int /*size*/) { return kError; }
bool HostNetwork::Bind(Socket /*socket*/, uint32_t /*ip*/, uint16_t /*port*/) { return false; }
bool HostNetwork::Listen(Socket /*socket*/) { return false; }
HostNetwork::Socket HostNetwork::Accept(Socket /*socket*/, uint32_t& /*ip*/, uint16_t& /*port*/) { return kNoSocket; }
uint16_t HostNetwork::LocalPort(Socket /*socket*/) { return 0; }
bool HostNetwork::Resolve(const std::string& /*host*/, uint32_t& /*ip*/) { return false; }
uint32_t HostNetwork::LocalAddress() { return 0x7F000001; }
bool HostNetwork::HttpGet(const std::string& /*host*/, uint16_t /*port*/, const std::string& /*path*/, uint64_t /*offset*/,
                          uint64_t /*size*/, HttpResult& result, int /*timeout_ms*/)
{
   result.error = "No network";
   return false;
}

#else

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketLength = int;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketLength = socklen_t;
#endif

namespace
{
#ifdef _WIN32
   using Native = SOCKET;
   const Native kInvalid = INVALID_SOCKET;
   bool WouldBlock()
   {
      const int error = WSAGetLastError();
      return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEALREADY;
   }
   void CloseNative(Native socket) { closesocket(socket); }
   bool SetNonBlocking(Native socket)
   {
      u_long on = 1;
      return ioctlsocket(socket, FIONBIO, &on) == 0;
   }
   constexpr int kNoSignal = 0;
#else
   using Native = int;
   const Native kInvalid = -1;
   bool WouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR; }
   void CloseNative(Native socket) { close(socket); }
   bool SetNonBlocking(Native socket)
   {
      const int flags = fcntl(socket, F_GETFL, 0);
      return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
   }
#ifdef MSG_NOSIGNAL
   constexpr int kNoSignal = MSG_NOSIGNAL;
#else
   constexpr int kNoSignal = 0;
#endif
#endif

   Native ToNative(HostNetwork::Socket socket) { return static_cast<Native>(socket); }

   sockaddr_in Address(uint32_t ip, uint16_t port)
   {
      sockaddr_in address;
      std::memset(&address, 0, sizeof address);
      address.sin_family = AF_INET;
      address.sin_addr.s_addr = htonl(ip);
      address.sin_port = htons(port);
      return address;
   }

   // Waits until the socket can be read (write false) or written, at most 'timeout_ms'
   bool WaitFor(Native socket, bool write, int timeout_ms)
   {
      fd_set set;
      FD_ZERO(&set);
      FD_SET(socket, &set);
      timeval timeout;
      timeout.tv_sec = timeout_ms / 1000;
      timeout.tv_usec = (timeout_ms % 1000) * 1000;
      const int ready = select(static_cast<int>(socket) + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &timeout);
      return ready > 0;
   }

   std::string Lower(std::string text)
   {
      for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      return text;
   }
}

HostNetwork::HostNetwork()
{
#ifdef _WIN32
   WSADATA data;
   WSAStartup(MAKEWORD(2, 2), &data);
#endif
}

HostNetwork::~HostNetwork()
{
#ifdef _WIN32
   WSACleanup();
#endif
}

HostNetwork::Socket HostNetwork::OpenTcp()
{
   const Native socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
   if (socket == kInvalid)
      return kNoSocket;
   if (!SetNonBlocking(socket))
   {
      CloseNative(socket);
      return kNoSocket;
   }
#if defined(SO_NOSIGPIPE)
   int on = 1;
   setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
   return static_cast<Socket>(socket);
}

void HostNetwork::Close(Socket socket)
{
   if (socket != kNoSocket) CloseNative(ToNative(socket));
}

bool HostNetwork::Connect(Socket socket, uint32_t ip, uint16_t port)
{
   const sockaddr_in address = Address(ip, port);
   if (connect(ToNative(socket), reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0)
      return true;
   return WouldBlock();
}

HostNetwork::Progress HostNetwork::ConnectProgress(Socket socket)
{
   const Native native = ToNative(socket);
   fd_set write_set, error_set;
   FD_ZERO(&write_set);
   FD_ZERO(&error_set);
   FD_SET(native, &write_set);
   FD_SET(native, &error_set);
   timeval none = { 0, 0 };
   const int ready = select(static_cast<int>(native) + 1, nullptr, &write_set, &error_set, &none);
   if (ready < 0)
      return Progress::Failed;
   if (ready == 0)
      return Progress::Pending;
   int error = 0;
   SocketLength length = sizeof error;
   if (getsockopt(native, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0 || error != 0)
      return Progress::Failed;
   return FD_ISSET(native, &write_set) ? Progress::Done : Progress::Failed;
}

int HostNetwork::Send(Socket socket, const unsigned char* data, int size)
{
   if (size <= 0)
      return 0;
   const auto sent = send(ToNative(socket), reinterpret_cast<const char*>(data), size, kNoSignal);
   if (sent >= 0)
      return static_cast<int>(sent);
   return WouldBlock() ? 0 : -1;
}

int HostNetwork::Receive(Socket socket, unsigned char* data, int size)
{
   if (size <= 0)
      return 0;
   const auto received = recv(ToNative(socket), reinterpret_cast<char*>(data), size, 0);
   if (received > 0)
      return static_cast<int>(received);
   if (received == 0)
      return kClosed;
   return WouldBlock() ? 0 : kError;
}

bool HostNetwork::Bind(Socket socket, uint32_t ip, uint16_t port)
{
   int on = 1;
   setsockopt(ToNative(socket), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
   const sockaddr_in address = Address(ip, port);
   return bind(ToNative(socket), reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
}

bool HostNetwork::Listen(Socket socket)
{
   return listen(ToNative(socket), 4) == 0;
}

HostNetwork::Socket HostNetwork::Accept(Socket socket, uint32_t& ip, uint16_t& port)
{
   sockaddr_in address;
   SocketLength length = sizeof address;
   const Native accepted = accept(ToNative(socket), reinterpret_cast<sockaddr*>(&address), &length);
   if (accepted == kInvalid)
      return kNoSocket;
   if (!SetNonBlocking(accepted))
   {
      CloseNative(accepted);
      return kNoSocket;
   }
   ip = ntohl(address.sin_addr.s_addr);
   port = ntohs(address.sin_port);
   return static_cast<Socket>(accepted);
}

uint16_t HostNetwork::LocalPort(Socket socket)
{
   sockaddr_in address;
   SocketLength length = sizeof address;
   if (getsockname(ToNative(socket), reinterpret_cast<sockaddr*>(&address), &length) != 0)
      return 0;
   return ntohs(address.sin_port);
}

bool HostNetwork::Resolve(const std::string& host, uint32_t& ip)
{
   HostNetwork network;   // Winsock started for this thread's use
   addrinfo hints;
   std::memset(&hints, 0, sizeof hints);
   hints.ai_family = AF_INET;
   hints.ai_socktype = SOCK_STREAM;
   addrinfo* found = nullptr;
   if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || found == nullptr)
      return false;
   ip = ntohl(reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr);
   freeaddrinfo(found);
   return true;
}

uint32_t HostNetwork::LocalAddress()
{
   // The address the host would use towards the internet : a UDP socket "connected" sends nothing
   HostNetwork network;
   uint32_t ip = 0x7F000001;
   const Native socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
   if (socket == kInvalid)
      return ip;
   const sockaddr_in remote = Address(0x08080808, 53);
   if (connect(socket, reinterpret_cast<const sockaddr*>(&remote), sizeof remote) == 0)
   {
      sockaddr_in local;
      SocketLength length = sizeof local;
      if (getsockname(socket, reinterpret_cast<sockaddr*>(&local), &length) == 0 && local.sin_addr.s_addr != 0)
         ip = ntohl(local.sin_addr.s_addr);
   }
   CloseNative(socket);
   return ip;
}

bool HostNetwork::HttpGet(const std::string& host, uint16_t port, const std::string& path,
                          uint64_t offset, uint64_t size, HttpResult& result, int timeout_ms)
{
   HostNetwork network;
   result = HttpResult();
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
   auto left = [&deadline]() {
      const auto now = std::chrono::steady_clock::now();
      return now >= deadline ? 0 : static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
   };

   {
      uint32_t ip = 0;
      if (!Resolve(host, ip))
      {
         result.error = "Host not found";
         return false;
      }
      const Socket socket = network.OpenTcp();
      if (socket == kNoSocket)
      {
         result.error = "No socket";
         return false;
      }
      const Native native = ToNative(socket);
      network.Connect(socket, ip, port);
      if (!WaitFor(native, true, left()) || network.ConnectProgress(socket) != Progress::Done)
      {
         network.Close(socket);
         result.error = "Connection failed";
         return false;
      }

      // The request of the ESP of the M4 Board (ESPFIRM.BIN v2.0.8) : "GET /%s HTTP/1.0\r\nHost: %s\r\nUser-Agent:
      // m4\r\n\r\n", no Range, no redirection
      const std::string request = "GET " + (path.empty() ? std::string("/") : path) + " HTTP/1.0\r\nHost: " + host
                                  + "\r\nUser-Agent: m4\r\n\r\n";
      size_t sent = 0;
      while (sent < request.size())
      {
         if (!WaitFor(native, true, left()))
            break;
         const int n = network.Send(socket, reinterpret_cast<const unsigned char*>(request.data()) + sent, static_cast<int>(request.size() - sent));
         if (n < 0)
            break;
         sent += static_cast<size_t>(n);
      }
      if (sent < request.size())
      {
         network.Close(socket);
         result.error = "Send failed";
         return false;
      }

      std::vector<unsigned char> response;
      unsigned char buffer[4096];
      bool closed = false;
      while (!closed)
      {
         if (!WaitFor(native, false, left()))
            break;
         const int n = network.Receive(socket, buffer, sizeof buffer);
         if (n > 0) response.insert(response.end(), buffer, buffer + n);
         else if (n == kClosed) closed = true;
         else if (n == kError) break;
      }
      network.Close(socket);
      if (!closed)
      {
         result.error = "Timeout";
         return false;
      }

      // Status line and headers
      const std::string text(response.begin(), response.end());
      const size_t end = text.find("\r\n\r\n");
      if (end == std::string::npos || text.compare(0, 5, "HTTP/") != 0)
      {
         result.error = "Bad response";
         return false;
      }
      const size_t space = text.find(' ');
      result.status = space != std::string::npos && space < end ? std::atoi(text.c_str() + space + 1) : 0;
      size_t line = text.find("\r\n") + 2;
      while (line < end)
      {
         const size_t next = text.find("\r\n", line);
         const std::string header = text.substr(line, next - line);
         const size_t colon = header.find(':');
         if (colon != std::string::npos)
         {
            const std::string name = Lower(header.substr(0, colon));
            std::string value = header.substr(colon + 1);
            value.erase(0, value.find_first_not_of(' '));
            if (name == "content-disposition")
            {
               const size_t at = Lower(value).find("filename=");
               if (at != std::string::npos)
               {
                  std::string file = value.substr(at + 9);
                  const size_t semicolon = file.find(';');
                  if (semicolon != std::string::npos) file = file.substr(0, semicolon);
                  file.erase(std::remove(file.begin(), file.end(), '"'), file.end());
                  result.file_name = file;
               }
            }
         }
         line = next + 2;
      }

      if (result.status != 200)
      {
         result.error = "HTTP error " + std::to_string(result.status);
         return false;
      }
      result.body.assign(response.begin() + static_cast<std::ptrdiff_t>(end + 4), response.end());
      // The bytes before 'offset' are skipped, as the M4 does (no Range)
      {
         if (offset >= result.body.size()) result.body.clear();
         else result.body.erase(result.body.begin(), result.body.begin() + static_cast<std::ptrdiff_t>(offset));
         if (size != 0 && result.body.size() > size) result.body.resize(static_cast<size_t>(size));
      }
      return true;
   }
}

#endif // CPCCORE_NO_HOST_NETWORK
