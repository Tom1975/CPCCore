#pragma once

#include <cstdint>
#include <string>
#include <vector>

// TCP/IP of the host for the devices with a network (the WiFi of the M4 Board) : non-blocking sockets the device polls
// from its clock, a host name lookup and an HTTP/1.0 GET. The blocking calls (Resolve, HttpGet) are for a thread of
// the device, never for the emulation thread.
//
// Addresses are IPv4, as a 32-bit number : a.b.c.d is (a << 24) | (b << 16) | (c << 8) | d.
class HostNetwork
{
public:
   using Socket = intptr_t;
   static constexpr Socket kNoSocket = -1;

   HostNetwork();
   ~HostNetwork();
   HostNetwork(const HostNetwork&) = delete;
   HostNetwork& operator=(const HostNetwork&) = delete;

   // A TCP socket, non-blocking. kNoSocket on error.
   Socket OpenTcp();
   void Close(Socket socket);

   // Connection in progress after Connect : Poll gives its end
   enum class Progress
   {
      Pending,
      Done,
      Failed
   };
   bool Connect(Socket socket, uint32_t ip, uint16_t port);
   Progress ConnectProgress(Socket socket);

   // Bytes sent (0 when the socket cannot take any now), -1 on error
   int Send(Socket socket, const unsigned char* data, int size);
   // Bytes received, 0 when none now, -1 when the peer closed the connection, -2 on error
   static constexpr int kClosed = -1;
   static constexpr int kError = -2;
   int Receive(Socket socket, unsigned char* data, int size);

   bool Bind(Socket socket, uint32_t ip, uint16_t port);
   bool Listen(Socket socket);
   // A connection waiting on a listening socket (non-blocking : kNoSocket when none), with the address of the peer
   Socket Accept(Socket socket, uint32_t& ip, uint16_t& port);
   // The local port of a bound socket (0 on error)
   uint16_t LocalPort(Socket socket);

   // Blocking : the IPv4 address of a host name ("localhost", "spinpoint.org", "10.0.0.1")
   static bool Resolve(const std::string& host, uint32_t& ip);
   // The IPv4 address of the host on its network (the address of the route to the internet), 127.0.0.1 when unknown
   static uint32_t LocalAddress();

   // Blocking HTTP/1.0 GET of http://host:port/path, 'size' bytes from 'offset' (size 0 : the whole file ; a Range
   // request, the bytes before 'offset' skipped when the server ignores it), redirections followed. 'file_name' :
   // the name of a Content-Disposition attachment, "" when none. False with 'error' when it fails.
   struct HttpResult
   {
      std::vector<unsigned char> body;
      std::string file_name;
      std::string error;
      int status = 0;
   };
   static bool HttpGet(const std::string& host, uint16_t port, const std::string& path, uint64_t offset, uint64_t size,
                       HttpResult& result, int timeout_ms = 10000);
};
