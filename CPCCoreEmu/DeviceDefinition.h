#pragma once

#include <memory>
#include <string>

#include "IExpansionDevice.h"

// Devices described by a definition file, no code : a JSON object that names a family of devices written once in
// CPCCore, and its parameters (docs/PERIPHERALS.md in SugarboxV2, "Device definitions").
//
//   {
//     "format": 1,
//     "id": "dktronics_256k",                  lower case letters, digits, '_' ; not the id of another device
//     "name": "DK'tronics 256K RAM",
//     "description": "...",                    optional
//     "machines": ["464", "664", "6128"],     optional : 464 664 6128 464plus 6128plus gx4000
//     "type": "ram_expansion",                 or "rom_board"
//     ... the parameters of the type
//   }
//
// - "rom_board" (RomBoard) : "sockets" (1-16), "first_number" (0-255, ROM number of the socket 0),
//   "decoded_bits" (8 or 4), "roms" : { "<socket>": "file.rom" } the ROMs by default (relative to the ROM directory).
// - "ram_expansion" (RamExpansion) : "banks" (1-64, 64 KB each), "first_bank" (0-63), "bank_scheme" ("data" :
//   D5-D3 only, "address" : and A10-A8).
// Every member not listed here is an error : a misspelt parameter does not silently take its default.
namespace DeviceDefinition
{
   constexpr int kFormat = 1;

   // A device for the expansion connector, nullptr with the reason in 'error'.
   std::unique_ptr<IExpansionDevice> Create(const std::string& json_text, std::string& error);
}
