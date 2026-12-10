#pragma once

// C RunTime Header Files
#include <stdlib.h>
#include <string>
#include <vector>
#include <stdlib.h>
#include <memory.h>
#include "Screen.h"

// SFML
#include <SFML/Graphics.hpp>

// Display
class CDisplay : public IDisplay
{
public :
   CDisplay ();
   virtual ~CDisplay ();

   // Screenshot detection
   bool InitScreenshotDetection(const char* pathFile);
   bool IsScreenshotFound();
   void TakeScreenshot(const char* pathFile);
   bool IsScreenshotTaken() 
   {
      return screenshot_take_;
   }

   void SyncOnFrame(bool set) override {} ;
   virtual unsigned int ConvertRGB(unsigned int rgb);
   virtual void SetScanlines ( int scan ) {};
   virtual void ScreenshotToFile(const char* pathFile);
   virtual bool CompareScreenshot(const char* pathFile);
   virtual void Display() {};
   virtual bool AFrameIsReady  () {return true;};
   virtual void Config () {};
   virtual const char* GetInformations () { return "TCL GDI";};
   virtual int GetWidth () ;
   virtual int GetHeight () ;
   virtual void HSync () ;
   virtual void VSync (bool bDbg) ;
   virtual void StartSync();
   virtual void WaitVbl () ;
   virtual int* GetVideoBuffer (int y) ;
   virtual void Reset () ;
   virtual void Screenshot (const char* scr_path){};
   virtual void ScreenshotEveryFrame(int bSetOn) {};
   virtual bool IsEveryFrameScreened() {
      return false;
   }
   virtual bool IsDisplayed() { return true;/* m_bShow;*/ };
   virtual void FullScreenToggle (){};
   virtual void ForceFullScreen (bool bSetFullScreen ){}
   virtual void WindowChanged (int xIn, int yIn, int wndWidth, int wndHeight){};
   virtual bool SetSyncWithVbl ( int speed ){return false; };
   virtual bool IsWaitHandled() { return false; };
   virtual bool GetBlackScreenInterval () { return false ;};
   virtual void SetBlackScreenInterval (bool bBS) { };

   void Init (bool show);
   void Show ( bool bShow );
   virtual void StopMessaging  ( bool bStop ){stop_=bStop;};

   virtual void SetSize (SizeEnum size){};
   virtual SizeEnum  GetSize () { return S_STANDARD; };


   virtual void ResetLoadingMedia() {};
   virtual void SetLoadingMedia() {};

   virtual void ResetDragnDropDisplay () {};
   virtual void SetDragnDropDisplay  ( int type ){};
   virtual void SetCurrentPart (int x, int y ){};
   virtual int GetDnDPart () { return 0;};

protected:
   // Screenshot detection
   bool screenshot_detection_;
   bool screenshot_found_;
   bool screenshot_take_;
   std::string screenshot_name_;

   bool m_bShow;
   bool stop_; 
   // Displayed window : 
   int m_X, m_Y;
   int m_Width;
   int m_Height;

   // Last finished frame, in memory : without a window, no OpenGL context nor X11 connection is opened.
   // Only the part that is ever read (the window and the screenshots) is kept : it is copied at each VSync.
   static const int kFrameX = 143, kFrameY = 47, kFrameWidth = 680, kFrameHeight = 510;
   std::vector<int> frame_;
   // The 680 x 500 picture of the screenshots, taken from frame_ (same pixels as before : copied with its
   // alpha onto an opaque black picture)
   void FrameShot(sf::Image& shot) const;
   void KeepFrame();
   // Only with a window
   sf::Texture* framebuffer_;
   sf::RenderWindow *window_;

   sf::Image screenshot_texture_;
   const unsigned char* screenshot_buffer_;
   int* framebufferArray_;
};
