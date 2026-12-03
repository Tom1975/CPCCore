#include "stdafx.h"
#include "AuxPort.h"
#include "CRTC.h"

void AuxPort::PulseLpen()
{
   if (present_ && crtc_ != nullptr)
      crtc_->LightPenStrobe();
}
