#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Little endian writer and reader for the saved state of a device (IDevice::SaveState / LoadState) : bytes, integers,
// byte strings with their length. The reader never reads past its data : Ok() turns false and every later read gives
// 0 or empty.
class StateWriter
{
public:
   explicit StateWriter(std::vector<unsigned char>& out) : out_(out) {}
   void U8(unsigned int value) { out_.push_back(static_cast<unsigned char>(value)); }
   void Bool(bool value) { U8(value ? 1 : 0); }
   void U32(uint64_t value)
   {
      for (int i = 0; i < 4; i++) out_.push_back(static_cast<unsigned char>(value >> (8 * i)));
   }
   void U64(uint64_t value)
   {
      U32(value & 0xFFFFFFFFu);
      U32(value >> 32);
   }
   void Bytes(const unsigned char* data, size_t size)
   {
      U32(size);
      out_.insert(out_.end(), data, data + size);
   }
   void Bytes(const std::vector<unsigned char>& data) { Bytes(data.data(), data.size()); }
   void Text(const std::string& text) { Bytes(reinterpret_cast<const unsigned char*>(text.data()), text.size()); }

private:
   std::vector<unsigned char>& out_;
};

class StateReader
{
public:
   StateReader(const unsigned char* data, size_t size) : data_(data), size_(size) {}
   bool Ok() const { return ok_; }
   unsigned int U8()
   {
      if (!Need(1)) return 0;
      return data_[at_++];
   }
   bool Bool() { return U8() != 0; }
   uint64_t U32()
   {
      if (!Need(4)) return 0;
      uint64_t value = 0;
      for (int i = 0; i < 4; i++) value |= static_cast<uint64_t>(data_[at_++]) << (8 * i);
      return value;
   }
   uint64_t U64()
   {
      const uint64_t low = U32();
      return low | (U32() << 32);
   }
   std::vector<unsigned char> Bytes()
   {
      const uint64_t size = U32();
      if (!Need(size)) return {};
      std::vector<unsigned char> data(data_ + at_, data_ + at_ + size);
      at_ += static_cast<size_t>(size);
      return data;
   }
   std::string Text()
   {
      const std::vector<unsigned char> data = Bytes();
      return std::string(data.begin(), data.end());
   }

private:
   bool Need(uint64_t size)
   {
      if (ok_ && size <= size_ - at_) return true;
      ok_ = false;
      return false;
   }
   const unsigned char* data_;
   size_t size_;
   size_t at_ = 0;
   bool ok_ = true;
};
