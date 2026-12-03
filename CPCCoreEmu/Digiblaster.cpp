#include "stdafx.h"
#include "Digiblaster.h"
#include "SoundMixer.h"

void Digiblaster::Plugged(PrinterPort* port)
{
   IPrinterDevice::Plugged(port);
   if (mixer_ != nullptr)
      mixer_->AddExternalSource(this);
}

void Digiblaster::Unplugged()
{
   if (mixer_ != nullptr)
      mixer_->RemoveExternalSource(this);
   IPrinterDevice::Unplugged();
}
