#pragma once
uint32_t maxPopupRenderUs=0;
uint32_t lastPopupRenderUs=0;

uint16_t popupGlassPixel(int px,int py,const uint16_t *blur,const uint16_t *frame) {
  constexpr int BW=SCREEN_W/4,BH=SCREEN_H/4;
  uint32_t r=0,g=0,b=0;
  if(blur) {
    const int bx=px/4,by=py/4,fx=px%4,fy=py%4;
    const int nx=min(bx+1,BW-1),ny=min(by+1,BH-1);
    const uint16_t samples[4]={blur[by*BW+bx],blur[by*BW+nx],blur[ny*BW+bx],blur[ny*BW+nx]};
    const int weights[4]={(4-fx)*(4-fy),fx*(4-fy),(4-fx)*fy,fx*fy};
    for(int i=0;i<4;++i) {r+=(samples[i]>>11)*weights[i];g+=((samples[i]>>5)&63)*weights[i];b+=(samples[i]&31)*weights[i];}
    r/=16;g/=16;b/=16;
  } else {
    const uint16_t p=frame[py*SCREEN_W+px];r=p>>11;g=(p>>5)&63;b=p&31;
  }
  // 44% blurred scene plus 56% dark purple tint keeps white text readable.
  r=(r*7+3*9)/16;g=(g*7+3*9)/16;b=(b*7+6*9)/16;
  return (r<<11)|(g<<5)|b;
}

// Downsample and blur the rendered page, then composite a dark glass layer.
// Scratch storage is allocated once in PSRAM, independently of the canvas.
void popupGlass(int16_t x,int16_t y,int16_t w,int16_t h) {
  constexpr int BW=SCREEN_W/4, BH=SCREEN_H/4;
  static uint16_t *scratch=nullptr;
  static uint16_t *glass=nullptr;
  static int glassRows=0,oldY=-1;
  static bool cached=false;
  static uint32_t oldRevision=0,oldRemaining=0,oldMinute=0,oldClock=0,oldFlags=0;
  const uint32_t remaining=dashboardPage?pomoRemaining():0;
  const uint32_t minute=time(nullptr)/60;
  const uint32_t clock=uint32_t(uint8_t(currentHour[0])) | uint32_t(uint8_t(currentHour[1]))<<8 |
                       uint32_t(uint8_t(currentMinute[0]))<<16 | uint32_t(uint8_t(currentMinute[1]))<<24;
  const uint32_t flags=uint32_t(dashboardPage) | uint32_t(notificationPanel)<<1 | uint32_t(dashboard.online)<<2 |
                       uint32_t(clockReady)<<3 | uint32_t(dashboard.weatherValid)<<4 |
                       uint32_t(taskOffset)<<8 | uint32_t(noticeOffset)<<16;
  bool rebuild=!cached || oldRevision!=dashboard.revision || oldRemaining!=remaining ||
               oldMinute!=minute || oldClock!=clock || oldFlags!=flags || oldY!=y;
  if(glassRows!=h) {
    if(glass)heap_caps_free(glass);
    glass=static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W*h*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    glassRows=glass?h:0;rebuild=true;
  }
  if(!scratch)scratch=static_cast<uint16_t *>(heap_caps_malloc(BW*BH*4,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  uint16_t *frame=canvas->getFramebuffer();
  if(scratch && rebuild) {
    for(int by=0;by<BH;++by)for(int bx=0;bx<BW;++bx) {
      uint32_t r=0,g=0,b=0;
      for(int dy=0;dy<4;++dy)for(int dx=0;dx<4;++dx) {
        const uint16_t p=frame[(by*4+dy)*SCREEN_W+bx*4+dx];
        r+=p>>11;g+=(p>>5)&63;b+=p&31;
      }
      scratch[by*BW+bx]=((r/16)<<11)|((g/16)<<5)|(b/16);
    }
    uint16_t *src=scratch,*dst=scratch+BW*BH;
    for(int pass=0;pass<2;++pass) {
      for(int by=0;by<BH;++by)for(int bx=0;bx<BW;++bx) {
        uint32_t r=0,g=0,b=0;
        for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
          const uint16_t p=src[constrain(by+dy,0,BH-1)*BW+constrain(bx+dx,0,BW-1)];
          r+=p>>11;g+=(p>>5)&63;b+=p&31;
        }
        dst[by*BW+bx]=((r/9)<<11)|((g/9)<<5)|(b/9);
      }
      uint16_t *swap=src;src=dst;dst=swap;
    }
    oldRevision=dashboard.revision;oldRemaining=remaining;oldMinute=minute;
    oldClock=clock;oldFlags=flags;oldY=y;cached=true;
  }
  if(glass && rebuild) {
    for(int row=0;row<h;++row)for(int px=0;px<SCREEN_W;++px)
      glass[row*SCREEN_W+px]=popupGlassPixel(px,constrain(int(y)+row,0,int(SCREEN_H)-1),scratch,frame);
  }
  // Clip before accessing the framebuffer, including during popup swipes.
  for(int py=max(0,int(y));py<min(int(SCREEN_H),int(y+h));++py) {
      const int ly=py-y;
      const int cy=ly<10?9-ly:ly>=h-10?ly-(h-10):0;
      int inset=0;
      while(inset<10 && (9-inset)*(9-inset)+cy*cy>100)++inset;
      const int left=max(0,int(x)+inset),right=min(int(SCREEN_W),int(x+w)-inset);
      if(left>=right)continue;
      if(glass)memcpy(frame+py*SCREEN_W+left,glass+ly*SCREEN_W+left,(right-left)*2);
      else for(int px=left;px<right;++px)frame[py*SCREEN_W+px]=popupGlassPixel(px,py,scratch,frame);
  }
  gfx->drawRoundRect(x,y,w,h,10,0x7353);
}

// Classic glyphs at 1.5x: 9px advance / 12px height, 25% smaller than scale 2.
void popupText(const char *value,int16_t x,int16_t y,uint16_t color) {
  for(size_t i=0;value[i];++i) {
    unsigned char ch=value[i];if(ch<32 || ch>126)ch='?';
    for(int col=0;col<5;++col) {
      const uint8_t bits=pgm_read_byte(&font[ch*5+col]);
      for(int row=0;row<8;++row)if(bits&(1U<<row)) {
        const int x0=x+static_cast<int>(i)*9+col*3/2,y0=y+row*3/2;
        gfx->fillRect(x0,y0,(col+1)*3/2-col*3/2,(row+1)*3/2-row*3/2,color);
      }
    }
  }
}

void popupWrapped(const char *value,int16_t x,int16_t y,uint16_t width,uint8_t lines,uint16_t color) {
  const size_t columns=min(size_t(70),size_t(width/9));
  if(!columns)return;
  const char *cursor=value;
  for(uint8_t row=0;row<lines && *cursor;++row) {
    while(*cursor==' ' || *cursor=='\n' || *cursor=='\r')++cursor;
    size_t n=min(columns,strlen(cursor));
    for(size_t i=0;i<n;++i)if(cursor[i]=='\n' || cursor[i]=='\r') {n=i;break;}
    if(strlen(cursor)>n && n==columns) {
      size_t space=n;while(space>columns/2 && cursor[space]!=' ')--space;
      if(space>columns/2)n=space;
    }
    if(!n) {if(*cursor)++cursor;continue;}
    char line[72];memcpy(line,cursor,n);line[n]=0;cursor+=n;
    if(row+1==lines && *cursor && n>=3)memcpy(line+n-3,"...",3);
    popupText(line,x,y+row*14,color);
  }
}
