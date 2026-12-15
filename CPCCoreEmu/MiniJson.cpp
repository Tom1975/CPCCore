#include "stdafx.h"
#include "MiniJson.h"

#include <cmath>
#include <cstdlib>

class MiniJson::Reader
{
public:
   Reader(const std::string& text) : text_(text) {}

   std::unique_ptr<MiniJson> Document(std::string& error)
   {
      std::unique_ptr<MiniJson> value = Value(0);
      if (value != nullptr)
      {
         SkipSpaces();
         if (at_ != text_.size())
         {
            Fail("text after the value");
            value.reset();
         }
      }
      if (value == nullptr)
         error = error_;
      return value;
   }

private:
   static constexpr int kMaxDepth = 64;

   void Fail(const char* what)
   {
      if (!error_.empty()) return;
      // Line and column of the error, from 1
      size_t line = 1, column = 1;
      for (size_t i = 0; i < at_ && i < text_.size(); i++)
      {
         if (text_[i] == '\n') { line++; column = 1; }
         else column++;
      }
      error_ = std::string(what) + " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")";
   }

   void SkipSpaces()
   {
      while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n'))
         at_++;
   }

   bool Literal(const char* word)
   {
      const std::string expected(word);
      if (text_.compare(at_, expected.size(), expected) != 0)
         return false;
      at_ += expected.size();
      return true;
   }

   std::unique_ptr<MiniJson> Value(int depth)
   {
      if (depth > kMaxDepth)
      {
         Fail("too deep");
         return nullptr;
      }
      SkipSpaces();
      if (at_ >= text_.size())
      {
         Fail("value expected");
         return nullptr;
      }
      std::unique_ptr<MiniJson> value(new MiniJson());
      const char c = text_[at_];
      if (c == '{')
      {
         value->type_ = Type::Object;
         at_++;
         SkipSpaces();
         if (at_ < text_.size() && text_[at_] == '}') { at_++; return value; }
         while (true)
         {
            SkipSpaces();
            std::string name;
            if (at_ >= text_.size() || text_[at_] != '"' || !String(name)) { Fail("member name expected"); return nullptr; }
            SkipSpaces();
            if (at_ >= text_.size() || text_[at_] != ':') { Fail("':' expected"); return nullptr; }
            at_++;
            std::unique_ptr<MiniJson> member = Value(depth + 1);
            if (member == nullptr) return nullptr;
            value->members_.emplace_back(name, std::move(member));
            SkipSpaces();
            if (at_ < text_.size() && text_[at_] == ',') { at_++; continue; }
            if (at_ < text_.size() && text_[at_] == '}') { at_++; return value; }
            Fail("',' or '}' expected");
            return nullptr;
         }
      }
      if (c == '[')
      {
         value->type_ = Type::Array;
         at_++;
         SkipSpaces();
         if (at_ < text_.size() && text_[at_] == ']') { at_++; return value; }
         while (true)
         {
            std::unique_ptr<MiniJson> item = Value(depth + 1);
            if (item == nullptr) return nullptr;
            value->items_.push_back(std::move(item));
            SkipSpaces();
            if (at_ < text_.size() && text_[at_] == ',') { at_++; continue; }
            if (at_ < text_.size() && text_[at_] == ']') { at_++; return value; }
            Fail("',' or ']' expected");
            return nullptr;
         }
      }
      if (c == '"')
      {
         value->type_ = Type::String;
         if (!String(value->string_)) return nullptr;
         return value;
      }
      if (Literal("true")) { value->type_ = Type::Bool; value->bool_ = true; return value; }
      if (Literal("false")) { value->type_ = Type::Bool; value->bool_ = false; return value; }
      if (Literal("null")) { value->type_ = Type::Null; return value; }
      if (c == '-' || (c >= '0' && c <= '9'))
      {
         const size_t start = at_;
         if (text_[at_] == '-') at_++;
         while (at_ < text_.size() && ((text_[at_] >= '0' && text_[at_] <= '9') || text_[at_] == '.' || text_[at_] == 'e'
                || text_[at_] == 'E' || text_[at_] == '+' || text_[at_] == '-'))
            at_++;
         const std::string number = text_.substr(start, at_ - start);
         char* end = nullptr;
         value->number_ = std::strtod(number.c_str(), &end);
         if (end == nullptr || *end != 0 || number == "-") { at_ = start; Fail("bad number"); return nullptr; }
         value->type_ = Type::Number;
         return value;
      }
      Fail("value expected");
      return nullptr;
   }

   static void Utf8(unsigned int code, std::string& out)
   {
      if (code < 0x80) out += static_cast<char>(code);
      else if (code < 0x800) { out += static_cast<char>(0xC0 | (code >> 6)); out += static_cast<char>(0x80 | (code & 0x3F)); }
      else if (code < 0x10000)
      {
         out += static_cast<char>(0xE0 | (code >> 12));
         out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
         out += static_cast<char>(0x80 | (code & 0x3F));
      }
      else
      {
         out += static_cast<char>(0xF0 | (code >> 18));
         out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
         out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
         out += static_cast<char>(0x80 | (code & 0x3F));
      }
   }

   bool Hex4(unsigned int& code)
   {
      if (at_ + 4 > text_.size()) return false;
      code = 0;
      for (int i = 0; i < 4; i++)
      {
         const char h = text_[at_++];
         code <<= 4;
         if (h >= '0' && h <= '9') code |= h - '0';
         else if (h >= 'a' && h <= 'f') code |= h - 'a' + 10;
         else if (h >= 'A' && h <= 'F') code |= h - 'A' + 10;
         else return false;
      }
      return true;
   }

   // At the opening quote
   bool String(std::string& out)
   {
      at_++;
      while (at_ < text_.size())
      {
         const char c = text_[at_++];
         if (c == '"') return true;
         if (static_cast<unsigned char>(c) < 0x20) { at_--; Fail("control character in a string"); return false; }
         if (c != '\\') { out += c; continue; }
         if (at_ >= text_.size()) break;
         const char e = text_[at_++];
         switch (e)
         {
         case '"': out += '"'; break;
         case '\\': out += '\\'; break;
         case '/': out += '/'; break;
         case 'b': out += '\b'; break;
         case 'f': out += '\f'; break;
         case 'n': out += '\n'; break;
         case 'r': out += '\r'; break;
         case 't': out += '\t'; break;
         case 'u':
         {
            unsigned int code = 0;
            if (!Hex4(code)) { Fail("bad \\u escape"); return false; }
            // A surrogate pair
            if (code >= 0xD800 && code < 0xDC00 && text_.compare(at_, 2, "\\u") == 0)
            {
               at_ += 2;
               unsigned int low = 0;
               if (!Hex4(low) || low < 0xDC00 || low >= 0xE000) { Fail("bad surrogate pair"); return false; }
               code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            }
            Utf8(code, out);
            break;
         }
         default:
            at_--;
            Fail("bad escape");
            return false;
         }
      }
      Fail("unterminated string");
      return false;
   }

   const std::string& text_;
   size_t at_ = 0;
   std::string error_;
};

std::unique_ptr<MiniJson> MiniJson::Parse(const std::string& text, std::string& error)
{
   Reader reader(text);
   return reader.Document(error);
}

bool MiniJson::IsInteger() const
{
   return type_ == Type::Number && std::floor(number_) == number_ && number_ >= -2147483648.0 && number_ <= 2147483647.0;
}

const MiniJson* MiniJson::Find(const std::string& name) const
{
   for (const auto& member : members_)
      if (member.first == name) return member.second.get();
   return nullptr;
}
