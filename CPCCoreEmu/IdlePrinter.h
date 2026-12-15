#pragma once

#include "IPrinterDevice.h"

// A printer switched on and ready, whose output goes nowhere : BUSY stays low. The default device of the printer
// connector (what the emulator always had : the firmware can print without waiting).
class IdlePrinter : public IPrinterDevice
{
public:
   const char* Id() const override { return "idle_printer"; }
   const char* Name() const override { return "Printer (output discarded)"; }
   const char* Description() const override { return "A printer always ready : what it receives is thrown away"; }
   void Pins(unsigned char /*data*/, bool /*strobe*/) override {}
};
