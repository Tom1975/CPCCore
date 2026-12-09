#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

// A small JSON reader for the device definitions (DeviceDefinition.h) : CPCCore builds on its own, without the json
// library of the frontends. Objects, arrays, strings (\uXXXX gives UTF-8), numbers, true / false / null ; no
// comments. Parse returns nullptr on an error, with its position in 'error'.
class MiniJson
{
public:
   enum class Type { Null, Bool, Number, String, Array, Object };

   static std::unique_ptr<MiniJson> Parse(const std::string& text, std::string& error);

   Type GetType() const { return type_; }
   bool IsNull() const { return type_ == Type::Null; }
   bool IsBool() const { return type_ == Type::Bool; }
   bool IsNumber() const { return type_ == Type::Number; }
   bool IsString() const { return type_ == Type::String; }
   bool IsArray() const { return type_ == Type::Array; }
   bool IsObject() const { return type_ == Type::Object; }

   bool Bool() const { return bool_; }
   double Number() const { return number_; }
   // An integer number (no fraction) that fits an int
   bool IsInteger() const;
   int Integer() const { return static_cast<int>(number_); }
   const std::string& String() const { return string_; }
   const std::vector<std::unique_ptr<MiniJson>>& Items() const { return items_; }
   // Members in the order of the text
   const std::vector<std::pair<std::string, std::unique_ptr<MiniJson>>>& Members() const { return members_; }
   // Member of an object, nullptr when it has none with this name
   const MiniJson* Find(const std::string& name) const;

private:
   class Reader;

   Type type_ = Type::Null;
   bool bool_ = false;
   double number_ = 0.0;
   std::string string_;
   std::vector<std::unique_ptr<MiniJson>> items_;
   std::vector<std::pair<std::string, std::unique_ptr<MiniJson>>> members_;
};
