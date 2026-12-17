
#include "Display.h"

#include <SFML/Window.hpp>

#define REAL_DISP_X  1024 //832 //1024 // 768
#define REAL_DISP_Y  624 //-16 //624 //576

#define DISP_WIDTH    1024
#define DISP_HEIGHT   624

#define DISP_WINDOW_X   800
#define DISP_WINDOW_Y   600


CDisplay::CDisplay () : screenshot_detection_(false), 
                        window_(nullptr), 
                        framebuffer_(nullptr), 
                        framebufferArray_(nullptr),
                        screenshot_take_(false),
                        // GetVideoBuffer(y) steps two framebuffer lines at a time
                        m_Width(REAL_DISP_X),
                        m_Height(REAL_DISP_Y / 2)

{
}

CDisplay::~CDisplay()
{
   delete framebuffer_;
   delete window_;
   delete[]framebufferArray_;

}

unsigned int CDisplay::ConvertRGB(unsigned int rgb)
{
   return  (0xFF000000 | ((rgb & 0xFF)<<16) | ((rgb & 0xFF00) ) | ((rgb & 0xFF0000)>>16));
}

int CDisplay::GetWidth ()
{
   return m_Width;
}

int CDisplay::GetHeight ()
{
   return m_Height; //REAL_DISP_Y;
}

int* CDisplay::GetVideoBuffer (int y )
{
   const int row = y * 2;
   if (keep_rows_) SaveRow(row);
   beam_rows_[1] = beam_rows_[0];
   beam_rows_[0] = row;
   return &framebufferArray_[ REAL_DISP_X * row];
}

// The kept pixels of this row of the frame buffer go into frame_, if they are not there yet
void CDisplay::SaveRow(int row)
{
   const int kept = row - kFrameY;
   if (kept < 0 || kept >= kFrameHeight || row_kept_[kept] == generation_) return;
   memcpy(&frame_[kept * kFrameWidth], &framebufferArray_[row * REAL_DISP_X + kFrameX], kFrameWidth * sizeof(int));
   row_kept_[kept] = generation_;
}

void CDisplay::MaterializeFrame()
{
   for (int y = 0; y < kFrameHeight; ++y) SaveRow(kFrameY + y);
}

void CDisplay::Reset () 
{
   if (!row_kept_.empty()) MaterializeFrame();
   memset( framebufferArray_ , 0, REAL_DISP_X * REAL_DISP_Y*4);
}

void CDisplay::Show ( bool bShow )
{
   m_bShow = bShow;
   if (window_)
      window_->setVisible(bShow);
}

void CDisplay::Init (bool show)
{
   if (show)
   {
      window_ = new sf::RenderWindow(sf::VideoMode(680, 500), "My window");
      framebuffer_ = new sf::Texture();
      if (!framebuffer_->create(REAL_DISP_X, REAL_DISP_Y))
      {
         // error...
      }
   }
   framebufferArray_ = new int[REAL_DISP_X * REAL_DISP_Y ];
   frame_.assign(kFrameWidth * kFrameHeight, 0);
   row_kept_.assign(kFrameHeight, generation_);

   Reset();

}

bool CDisplay::InitScreenshotDetection(const char* pathFile)
{
   if (!screenshot_texture_.loadFromFile(pathFile))
   {
      // error
      return false;
   }
   screenshot_detection_ = true;
   screenshot_found_ = false;
   screenshot_buffer_ = screenshot_texture_.getPixelsPtr();
   return true;
}

bool CDisplay::IsScreenshotFound()
{
   return screenshot_found_;
}

bool CDisplay::CompareScreenshot(const char* pathFile)
{
   return false;

}

void CDisplay::TakeScreenshot(const char* pathFile)
{
   screenshot_name_ = pathFile;
   screenshot_take_ = true;
}
void CDisplay::FrameShot(sf::Image& shot)
{
   MaterializeFrame();
   // Rows 57 to 556 of the frame, columns 143 to 822
   sf::Image part;
   part.create(kFrameWidth, 500, (const sf::Uint8*)&frame_[(57 - kFrameY) * kFrameWidth]);
   shot.create(680, 500);
   shot.copy(part, 0, 0, { 0, 0, 680, 500 }, true);
}

void CDisplay::ScreenshotToFile(const char* pathFile)
{
   // Save screenshot to file
   sf::Image screen_shot;
   FrameShot(screen_shot);
   screen_shot.saveToFile(pathFile);

}

void CDisplay::HSync ()
{
}

void CDisplay::StartSync()
{

}

void CDisplay::KeepFrame()
{
   ++generation_;
   for (int row : beam_rows_)
      if (row >= 0) SaveRow(row);
}

void CDisplay::VSync (bool bDbg)
{
   // Add check screenshot (if necessary)
   if (screenshot_take_)
   {
      ScreenshotToFile(screenshot_name_.c_str());
      screenshot_take_ = false;
   }
   if (screenshot_detection_)
   {
      // Extract (143, 47, 680, 500) from current image
      sf::Image screen_shot;
      FrameShot(screen_shot);
      const unsigned char* screenshot_buffer = screen_shot.getPixelsPtr();

      // Compare 
      bool ok = true;
      for (int i = 0; i < 500 && ok; i++)
      {
         //if (memcmp(&screenshot_buffer_[i * REAL_DISP_X], &framebufferArray_[143 + (i + 47) * REAL_DISP_X], 680 * 4) != 0)
         if (memcmp(&screenshot_buffer_[i * REAL_DISP_X], &screenshot_buffer[ i  * REAL_DISP_X], 680 * 4) != 0)
         
            ok = false;
      }
      KeepFrame();

      if (ok)
      {
         screenshot_found_ = true;
         screenshot_detection_ = false;
      }
      else
      {
         screenshot_found_ = false;
      }

   }
   else
   {
      screenshot_found_ = false;
      KeepFrame();
   }

   if (window_)
   {
      if (m_bShow)
      {
         MaterializeFrame();
         framebuffer_->update((const sf::Uint8*)frame_.data(), kFrameWidth, kFrameHeight, kFrameX, kFrameY);
         sf::Sprite sprite;
         sprite.setTexture(*framebuffer_);
         sprite.setTextureRect(sf::IntRect(143, 47, 680, 500));

         window_->draw(sprite);
         window_->display();
      }
      sf::Event event;
      while (window_->pollEvent(event))
      {
         // process event...
      }
   }
   //Reset();
   if (stop_)
      return;

}

void CDisplay::WaitVbl ()
{
   //if (m_pDD7 != NULL) m_pDD7->WaitForVerticalBlank  (DDWAITVB_BLOCKBEGIN, NULL);
}

