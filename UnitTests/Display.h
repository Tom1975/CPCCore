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

   // Tests that never look at the screen : the rows of the frame buffer are not kept (see SetVideoOutput)
   void SetKeepRows(bool keep) { keep_rows_ = keep; }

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
   // Write pointer of the beam : only the monitor asks for it (it keeps writing the row it got)
   virtual int* GetVideoBuffer (int y) ;
   // Read only view of the same rows, for the tests (does not count as a row given to the beam)
   const int* VideoRows(int y) const { return &framebufferArray_[1024 * y * 2]; }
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
   bool keep_rows_ = true;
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
   // Only the part that is ever read (the window and the screenshots) is kept.
   // A VSync keeps the frame ; in a debug run, every break does too (a tape test breaks on each byte). The
   // copy is lazy, row by row : a row of the frame buffer is copied into frame_ just before the beam gets it
   // again (GetVideoBuffer), or at the VSync for the rows the beam may still write (the last two it got).
   // Until then, the kept row is the row of the frame buffer. Same pixels as a full copy at each VSync.
   static const int kFrameX = 143, kFrameY = 47, kFrameWidth = 680, kFrameHeight = 510;
   std::vector<int> frame_;
   // Generation of the kept frame for which each row of frame_ holds the kept pixels
   std::vector<unsigned int> row_kept_;
   unsigned int generation_ = 1;
   int beam_rows_[2] = { -1, -1 };
   void SaveRow(int row);
   void MaterializeFrame();
   // The 680 x 500 picture of the screenshots, taken from frame_ (same pixels as before : copied with its
   // alpha onto an opaque black picture)
   void FrameShot(sf::Image& shot);
   void KeepFrame();
   // Only with a window
   sf::Texture* framebuffer_;
   sf::RenderWindow *window_;

   sf::Image screenshot_texture_;
   const unsigned char* screenshot_buffer_;
   int* framebufferArray_;
};
