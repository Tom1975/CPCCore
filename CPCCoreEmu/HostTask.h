#pragma once

// HostTask : a host job whose result is read later (M4 Board : host name lookup, HTTP download).
//
// By default the job runs on its own thread (std::async). With CPCCORE_NO_HOST_NETWORK (bare metal, Circle :
// no threads, no sockets) it runs at once in Start : the network calls fail immediately there, so nothing waits.
// Same use in both cases : Start, then Ready / Get ; Wait before dropping a job in progress.

#include <utility>

#ifndef CPCCORE_NO_HOST_NETWORK
#include <chrono>
#include <future>

template <typename T>
class HostTask
{
public:
   template <typename F>
   void Start(F&& job) { future_ = std::async(std::launch::async, std::forward<F>(job)); }
   bool Valid() const { return future_.valid(); }
   bool Ready() const { return future_.valid() && future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
   void Wait() const { if (future_.valid()) future_.wait(); }
   T Get() { return future_.get(); }
   void Reset() { future_ = std::future<T>(); }

private:
   std::future<T> future_;
};

#else

template <typename T>
class HostTask
{
public:
   template <typename F>
   void Start(F&& job) { result_ = job(); valid_ = true; }
   bool Valid() const { return valid_; }
   bool Ready() const { return valid_; }
   void Wait() const {}
   T Get() { valid_ = false; return std::move(result_); }
   void Reset() { valid_ = false; result_ = T(); }

private:
   T result_{};
   bool valid_ = false;
};

#endif
