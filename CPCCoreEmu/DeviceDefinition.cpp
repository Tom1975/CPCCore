#include "stdafx.h"
#include "DeviceDefinition.h"

#include <set>

#include "MiniJson.h"
#include "RamExpansion.h"
#include "RomBoard.h"

namespace
{
   bool ValidId(const std::string& id)
   {
      if (id.empty() || id.size() > 32) return false;
      for (char c : id)
         if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
      return true;
   }

   // An integer member in [min, max], 'value' unchanged when absent
   bool ReadInteger(const MiniJson& object, const char* name, int min, int max, int& value, std::string& error)
   {
      const MiniJson* member = object.Find(name);
      if (member == nullptr) return true;
      if (!member->IsInteger() || member->Integer() < min || member->Integer() > max)
      {
         error = std::string("\"") + name + "\" : an integer from " + std::to_string(min) + " to " + std::to_string(max) + " is expected";
         return false;
      }
      value = member->Integer();
      return true;
   }

   bool ReadString(const MiniJson& object, const char* name, bool required, std::string& value, std::string& error)
   {
      const MiniJson* member = object.Find(name);
      if (member == nullptr)
      {
         if (required) error = std::string("\"") + name + "\" is missing";
         return !required;
      }
      if (!member->IsString())
      {
         error = std::string("\"") + name + "\" : a string is expected";
         return false;
      }
      value = member->String();
      return true;
   }

   bool ReadMachines(const MiniJson& object, unsigned int& machines, std::string& error)
   {
      const MiniJson* member = object.Find("machines");
      if (member == nullptr) return true;
      static const char* kNames[IDevice::kNbMachines] = { "464", "664", "6128", "464plus", "6128plus", "gx4000" };
      if (!member->IsArray() || member->Items().empty())
      {
         error = "\"machines\" : a list of machines is expected";
         return false;
      }
      machines = 0;
      for (const auto& item : member->Items())
      {
         int type = -1;
         for (int i = 0; i < IDevice::kNbMachines && item->IsString(); i++)
            if (item->String() == kNames[i]) type = i;
         if (type < 0)
         {
            error = "\"machines\" : 464, 664, 6128, 464plus, 6128plus or gx4000 is expected";
            return false;
         }
         machines |= IDevice::MachineBit(type);
      }
      return true;
   }

   bool OnlyMembers(const MiniJson& object, const std::set<std::string>& allowed, std::string& error)
   {
      for (const auto& member : object.Members())
      {
         if (allowed.count(member.first) == 0)
         {
            error = "unknown member \"" + member.first + "\"";
            return false;
         }
      }
      return true;
   }
}

std::unique_ptr<IExpansionDevice> DeviceDefinition::Create(const std::string& json_text, std::string& error)
{
   std::unique_ptr<MiniJson> document = MiniJson::Parse(json_text, error);
   if (document == nullptr)
      return nullptr;
   if (!document->IsObject())
   {
      error = "a JSON object is expected";
      return nullptr;
   }
   const MiniJson& root = *document;

   int format = 0;
   if (root.Find("format") == nullptr)
   {
      error = "\"format\" is missing";
      return nullptr;
   }
   if (!ReadInteger(root, "format", 1, 1000, format, error)) return nullptr;
   if (format != kFormat)
   {
      error = "\"format\" " + std::to_string(format) + " is not known by this version (" + std::to_string(kFormat) + ")";
      return nullptr;
   }

   std::string id, name, description, type;
   unsigned int machines = IDevice::kMachinesWithConnectors;
   if (!ReadString(root, "id", true, id, error) || !ReadString(root, "name", true, name, error)
       || !ReadString(root, "description", false, description, error) || !ReadString(root, "type", true, type, error)
       || !ReadMachines(root, machines, error))
      return nullptr;
   if (!ValidId(id))
   {
      error = "\"id\" : lower case letters, digits and '_' (32 at most)";
      return nullptr;
   }
   if (name.empty())
   {
      error = "\"name\" is empty";
      return nullptr;
   }
   const std::set<std::string> common = { "format", "id", "name", "description", "machines", "type" };

   if (type == "rom_board")
   {
      std::set<std::string> allowed = common;
      allowed.insert({ "sockets", "first_number", "decoded_bits", "roms" });
      if (!OnlyMembers(root, allowed, error)) return nullptr;
      RomBoard::Params board;
      board.id = id;
      board.name = name;
      board.machines = machines;
      if (!ReadInteger(root, "sockets", 1, RomBoard::kNbSockets, board.nb_sockets, error)
          || !ReadInteger(root, "first_number", 0, 255, board.first_number, error)
          || !ReadInteger(root, "decoded_bits", 4, 8, board.decoded_bits, error))
         return nullptr;
      if (board.decoded_bits != 4 && board.decoded_bits != 8)
      {
         error = "\"decoded_bits\" : 4 or 8 is expected";
         return nullptr;
      }
      board.description = !description.empty() ? description
         : std::to_string(board.nb_sockets) + " sockets of upper ROMs from the number " + std::to_string(board.first_number)
           + ", " + std::to_string(board.decoded_bits) + " bits decoded (ROMDIS)";
      board.default_roms.assign(board.nb_sockets, std::string());
      if (const MiniJson* roms = root.Find("roms"))
      {
         if (!roms->IsObject())
         {
            error = "\"roms\" : an object { \"<socket>\": \"file.rom\" } is expected";
            return nullptr;
         }
         for (const auto& rom : roms->Members())
         {
            int socket = -1;
            const std::string& key = rom.first;
            if (!key.empty() && key.size() <= 2 && key.find_first_not_of("0123456789") == std::string::npos)
               socket = std::stoi(key);
            if (socket < 0 || socket >= board.nb_sockets || !rom.second->IsString())
            {
               error = "\"roms\" : \"" + key + "\" is not a socket of the board with a file name";
               return nullptr;
            }
            board.default_roms[socket] = rom.second->String();
         }
      }
      return std::unique_ptr<IExpansionDevice>(new RomBoard(board));
   }

   if (type == "ram_expansion")
   {
      std::set<std::string> allowed = common;
      allowed.insert({ "banks", "first_bank", "bank_scheme" });
      if (!OnlyMembers(root, allowed, error)) return nullptr;
      RamExpansion::Params card;
      card.id = id;
      card.name = name;
      card.machines = machines;
      std::string scheme = "data";
      if (!ReadInteger(root, "banks", 1, RamExpansion::kMaxBanks, card.banks, error)
          || !ReadInteger(root, "first_bank", 0, RamExpansion::kMaxBanks - 1, card.first_bank, error)
          || !ReadString(root, "bank_scheme", false, scheme, error))
         return nullptr;
      if (scheme != "data" && scheme != "address")
      {
         error = "\"bank_scheme\" : \"data\" or \"address\" is expected";
         return nullptr;
      }
      card.scheme = (scheme == "address") ? RamExpansion::BankScheme::Address : RamExpansion::BankScheme::Data;
      const int last_bank = (card.scheme == RamExpansion::BankScheme::Address) ? 63 : 7;
      if (card.first_bank + card.banks - 1 > last_bank)
      {
         error = "the banks go past the bank " + std::to_string(last_bank) + " the register can select";
         return nullptr;
      }
      card.description = !description.empty() ? description
         : std::to_string(card.banks * 64) + " KB of RAM, banks " + std::to_string(card.first_bank) + " to "
           + std::to_string(card.first_bank + card.banks - 1) + " of the RAM configuration register (RAMDIS)";
      return std::unique_ptr<IExpansionDevice>(new RamExpansion(card));
   }

   error = "\"type\" : \"rom_board\" or \"ram_expansion\" is expected";
   return nullptr;
}
