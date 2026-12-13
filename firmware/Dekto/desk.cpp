#include "desk.h"
#include "gfx.h"
#include "icons.h"
#include "mascot.h"
#include "wallclock.h"
#include <cmath>
#include <initializer_list>
#include <string.h>
#include <stdlib.h>
#include "display.h"

// The desk objects are drawn in the mascot's idiom: a heavy black outline,
// solid black for whatever side faces away, white faces, and pattern only
// where a material wants it. One floor line and one oblique projection for
// the whole set, so they read as things standing on the same table.
namespace {
using namespace gfx;
struct Pt { int x,y; };
int origin;

// The objects are drawn on this floor line, in their own coordinates; `drop`
// moves the whole scene down to where it stands on screen, the way `origin`
// moves it across. Everything that draws adds it, so no part of an object can
// be left behind when the scene moves.
constexpr int FLOOR = 158, SCENE_DROP = 8;
static_assert(FLOOR + SCENE_DROP == Desk::MASCOT_FLOOR, "the splash lands the mascot here");
int drop = 0;

// Seconds the middle object has been in the middle, while it is animating;
// below zero when the desk is drawn still. Objects with a motion of their own
// (a pendulum, an orbit, an alarm) read it; everything else is moved whole.
float animT = -1;
constexpr int DESK_BACK = 84, DESK_FRONT = 192;

// Depth recedes right and upwards.
Pt project(int x,int depth,int height=0) { return {x+depth/2,FLOOR-depth/3-height}; }

// Ink is three pixels wide, the mascot's weight at the size these are drawn.
void ink(Pt a,Pt b,uint8_t color=BLACK) {
  for(int oy=-1;oy<=1;++oy)for(int ox=-1;ox<=1;++ox)
    line(origin+a.x+ox,a.y+drop+oy,origin+b.x+ox,b.y+drop+oy,color);
}
// Detail lines: two pixels.
void stroke(int x,int y,int xx,int yy) {
  y+=drop;yy+=drop;
  line(origin+x,y,origin+xx,yy,BLACK);line(origin+x+1,y,origin+xx+1,yy,BLACK);
  line(origin+x,y+1,origin+xx,yy+1,BLACK);
}
void hair(int x,int y,int xx,int yy) { line(origin+x,y+drop,origin+xx,yy+drop,BLACK); }
void dot(int x,int y,int r=1) { fillCircle(origin+x,y+drop,r,BLACK); }
void wdot(int x,int y,int r=1) { fillCircle(origin+x,y+drop,r,WHITE); }

// Shades: WHITE, BLACK, 2 sparse stipple, 3 checker, 4 a 25% grid.
bool dotted(int shade,int x,int y) {
  switch(shade){
    case 2: return (x+2*((y/2)&1))%4==0 && y%2==0;
    case 3: return (x+y)&1;
    case 4: return !(x&1) && !(y&1);
    default: return false;
  }
}
void polygon(std::initializer_list<Pt> points,int shade=WHITE,bool outline=true) {
  const Pt* p=points.begin();int n=points.size(),lo=240,hi=0;
  for(auto v:points){if(v.y<lo)lo=v.y;if(v.y>hi)hi=v.y;}
  for(int y=lo;y<=hi;++y){
    int xs[20],count=0;
    for(int i=0;i<n;++i){Pt a=p[i],b=p[(i+1)%n];
      if(a.y==b.y || y<(a.y<b.y?a.y:b.y) || y>=(a.y>b.y?a.y:b.y))continue;
      int x=a.x+(int32_t)(y-a.y)*(b.x-a.x)/(b.y-a.y);
      int j=count++;while(j>0&&xs[j-1]>x){xs[j]=xs[j-1];--j;}xs[j]=x;
    }
    for(int i=0;i+1<count;i+=2){
      hline(origin+xs[i],y+drop,xs[i+1]-xs[i]+1,shade<2?shade:WHITE);
      if(shade>=2)for(int x=xs[i];x<=xs[i+1];++x)if(dotted(shade,x,y))pixel(origin+x,y+drop,BLACK);
    }
  }
  if(outline)for(int i=0;i<n;++i)ink(p[i],p[(i+1)%n]);
}
// A box: white top, solid black side, front as asked.
void slab(int x,int d,int z,int w,int depth,int h,int front=WHITE,int top=WHITE) {
  polygon({project(x,d,z+h),project(x,d+depth,z+h),project(x+w,d+depth,z+h),project(x+w,d,z+h)},top);
  polygon({project(x+w,d,z),project(x+w,d+depth,z),project(x+w,d+depth,z+h),project(x+w,d,z+h)},BLACK);
  polygon({project(x,d,z),project(x+w,d,z),project(x+w,d,z+h),project(x,d,z+h)},front);
}
void panel(int x,int y,int w,int h,int shade=WHITE) {polygon({{x,y},{x+w,y},{x+w,y+h},{x,y+h}},shade);}
// Filled ellipses: an outlined one is a black one with the inside put back,
// which is both bolder and far cheaper than stroking the curve.
void blob(int cx,int cy,int rx,int ry,int shade) {
  for(int y=-ry;y<=ry;++y){
    int dx=(int)std::lround(rx*std::sqrt(1.0-(double)y*y/((double)ry*ry)));
    hline(origin+cx-dx,cy+y+drop,2*dx+1,shade<2?shade:WHITE);
    if(shade>=2)for(int x=-dx;x<=dx;++x)if(dotted(shade,cx+x,cy+y))pixel(origin+cx+x,cy+y+drop,BLACK);
  }
}
void ellipse(int cx,int cy,int rx,int ry,int shade=WHITE) {
  blob(cx,cy,rx,ry,BLACK);
  if(rx>3&&ry>3)blob(cx,cy,rx-3,ry-3,shade);
}
void ring(int x,int y,int r,int shade=WHITE) {fillCircle(origin+x,y+drop,r,BLACK);if(r>3)blob(x,y,r-3,r-3,shade);}
void shadow(int x,int rx) {blob(x,FLOOR+2,rx,3,BLACK);}
float rad(float turns){return turns*6.2831853f;}
Pt polar(int cx,int cy,float r,float turns){return {cx+(int)std::lround(r*std::sin(rad(turns))),cy-(int)std::lround(r*std::cos(rad(turns)))};}

// ------------------------------------------------------------------ objects
// Every object is drawn in a 132 px column with its centre at 66.

// The Assistant is the mascot itself, standing on the desk.
void assistant(){
  shadow(66,42);
  if(animT<1.2f){Mascot::still(origin+66,FLOOR+drop,Desk::MASCOT_SCALE);return;}
  // Settled in the middle: it looks about and blinks, as it does in the app.
  float t=animT;
  bool blink=std::fmod(t,3.3f)<0.14f;
  Mascot::still(origin+66,FLOOR+drop,Desk::MASCOT_SCALE,blink?Mascot::STILL_BLINK:Mascot::STILL_OPEN,
                0.6f*std::sin(t*0.8f),0.15f+0.25f*std::sin(t*0.5f));
}

// A spiral-bound pad on its foot, a few lines written, a tab sticking out of
// its side and the corner turned up, with the pencil left lying in front.
void notepad(){
  shadow(70,44);
  slab(32,8,0,62,12,96);
  Pt f=project(32,8,96);                        // top-left of the front
  panel(f.x+62,f.y+30,8,10,BLACK);             // a sticky tab out of the side
  hair(f.x+12,f.y+8,f.x+12,f.y+94);            // the margin
  for(int y=f.y+18;y<f.y+92;y+=10)hair(f.x+4,y,f.x+58,y);
  stroke(f.x+16,f.y+14,f.x+40,f.y+14);stroke(f.x+44,f.y+14,f.x+54,f.y+14);
  stroke(f.x+16,f.y+24,f.x+48,f.y+24);
  stroke(f.x+16,f.y+34,f.x+30,f.y+34);dot(f.x+36,f.y+34,2);
  polygon({{f.x+50,f.y+96},{f.x+62,f.y+84},{f.x+50,f.y+84}},3);   // the dog-ear
  for(int x=f.x+6;x<f.x+60;x+=10){ring(x,f.y,5);dot(x,f.y+8,1);}
  // The pencil: eraser, ferrule, a striped hexagonal body and a sharpened tip.
  polygon({{56,160},{110,146},{113,153},{59,167}});
  hair(58,163,111,149);
  polygon({{48,162},{56,160},{59,167},{51,169}},BLACK);
  polygon({{110,146},{124,148},{113,153}});
  dot(122,148,2);
}

// Two tetrominoes stacked: cubes with the bevel a Tetris cell has, one piece
// black, one checkered, one white.
void cube(int x,int z,int face){
  slab(x,0,z,24,24,24,face==1?BLACK:face==2?3:WHITE);
  Pt f=project(x,0,z+24);
  f.y+=drop;
  if(face==1){for(int i=0;i<2;++i)rect(origin+f.x+6+i,f.y+6+i,12-2*i,12-2*i,WHITE);}
  else if(face==2){fillRect(origin+f.x+6,f.y+6,13,13,WHITE);rect(origin+f.x+6,f.y+6,13,13,BLACK);}
  else fillRect(origin+f.x+7,f.y+7,11,11,BLACK);
}
void blocks(){
  shadow(70,50);
  cube(22,0,1);cube(46,0,1);cube(70,0,2);
  cube(46,24,1);cube(70,24,2);
  cube(70,48,0);cube(94,0,2);
}

// The Moon is Our Friend, as a schoolroom orrery: the Earth with the game's
// googly eyes on a turned stand, and the Moon riding a wire orbit around it.
void orbitArc(float from,float to){
  Pt prev={64+(int)std::round(56*std::cos(from)),104+(int)std::round(15*std::sin(from))};
  for(int i=1;i<=24;++i){float a=from+(to-from)*i/24;
    Pt next={64+(int)std::round(56*std::cos(a)),104+(int)std::round(15*std::sin(a))};
    ink(prev,next);prev=next;}
}
void orrery(){
  shadow(64,38);
  ellipse(64,152,32,8,2);ellipse(64,148,32,8);
  panel(61,118,6,28,BLACK);
  // The Moon rides the orbit: on the near half it passes in front of the
  // Earth, on the far half behind it.
  float a=animT<0?0.42f:0.42f+animT*1.3f;
  int mx=64+(int)std::lround(52*std::cos(a)),my=104+(int)std::lround(15*std::sin(a)),r=15;
  bool front=std::sin(a)>0;
  auto moon=[&](){
    ring(mx,my,r);
    for(int y=-r+3;y<=r-3;++y)for(int x=-r+3;x<=r-3;++x)
      if(x*x+y*y<(r-3)*(r-3)&&(x+6)*(x+6)+y*y>(r-2)*(r-2)&&((x+y)&1))pixel(origin+mx+x,my+y+drop,BLACK);
    circle(origin+mx-4,my-3+drop,3,BLACK);circle(origin+mx+1,my+5+drop,2,BLACK);
  };
  orbitArc(3.1416f,6.2832f);                 // the far half, behind the Earth
  if(!front)moon();
  ring(64,90,34);
  blob(48,104,11,7,3);blob(80,110,12,6,3);blob(84,76,8,5,3);blob(56,70,6,4,3);
  ring(52,84,9);ring(76,84,9);dot(54,86,4);dot(78,86,4);wdot(52,83,1);wdot(76,83,1);
  stroke(58,100,70,100);                      // a small, pleased mouth
  orbitArc(0.0f,3.1416f);                    // the near half, in front
  if(front)moon();
}

// A twin-bell alarm clock on its feet: bells and hammer behind, a heavy rim,
// and a face that shows the time it is rather than a painted ten past ten.
void alarmClock(){
  shadow(66,42);
  ink({40,146},{30,FLOOR});ink({92,146},{102,FLOOR});
  ring(38,66,18,WHITE);blob(38,66,15,15,BLACK);blob(42,62,6,5,WHITE);
  ring(94,66,18,WHITE);blob(94,66,15,15,BLACK);blob(98,62,6,5,WHITE);
  // In the middle it rings now and then: the hammer flies between the bells
  // and the whole clock rattles.
  bool ringing=animT>1.2f&&std::fmod(animT,4.0f)>3.3f;
  int hx=ringing?(((int)(animT*30))&1?56:68):62;
  if(ringing)origin+=(int)std::lround(2*std::sin(animT*80));
  panel(hx,48,8,10,BLACK);ink({hx+4,58},{66,70});
  fillCircle(origin+66,110+drop,47,BLACK);
  fillCircle(origin+66,110+drop,40,WHITE);
  for(int i=0;i<12;++i){
    float t=i/12.0f;
    if(i%3==0)ink(polar(66,110,30,t),polar(66,110,36,t));
    else dot(polar(66,110,34,t).x,polar(66,110,34,t).y,1);
  }
  uint16_t m=Clock::minuteOfDay();if(m==0xFFFF)m=10*60+10;
  ink({66,110},polar(66,110,20,(m%720)/720.0f));
  ink({66,110},polar(66,110,30,(m%60)/60.0f));
  dot(66,110,4);wdot(66,110,1);
}

// A pyramid metronome: solid side, a scale on the front, the arm mid-swing
// with its sliding weight, on a plinth.
void metronome(){
  shadow(68,42);
  slab(26,0,0,82,24,8);
  polygon({{80,68},{92,62},{110,150},{98,158}},BLACK);
  polygon({{56,68},{80,68},{92,62},{68,62}});
  polygon({{30,150},{56,68},{80,68},{98,150}});
  polygon({{50,140},{60,92},{76,92},{86,140}},4);
  for(int y=98;y<136;y+=8)stroke(64,y,72,y);
  // The arm: mid-swing when still, swinging when in the middle.
  float a=animT<0?0.29f:0.38f*std::sin(animT*4.7f);
  float sa=std::sin(a),ca=std::cos(a);
  Pt tip={66+(int)std::lround(70*sa),150-(int)std::lround(70*ca)};
  ink({66,150},tip);
  float wx=66+31*sa,wy=150-31*ca;             // the weight, a third of the way up
  auto at=[&](float u,float v){return Pt{(int)std::lround(wx+u*ca+v*sa),(int)std::lround(wy+u*sa-v*ca)};};
  polygon({at(-7,-5),at(7,-5),at(7,5),at(-7,5)},BLACK);
  dot(66,150,4);
}

// A weather station: a dial showing sun behind a cloud, a thermometer, and a
// weathervane on the roof.
void weather(){
  shadow(68,42);
  ink({66,64},{66,46});
  // The vane turns in the wind: seen side-on it is long, end-on it is short.
  float c=animT<0?1:std::cos(animT*1.1f);
  auto vx=[&](float u){return 66+(int)std::lround(u*c);};
  if(std::fabs(c)>0.15f)
    polygon({{vx(-10),44},{vx(12),44},{vx(12),40},{vx(22),46},{vx(12),52},{vx(12),48},{vx(-10),48}},BLACK,false);
  else panel(64,40,4,12,BLACK);
  slab(26,0,0,80,22,86);
  Pt f=project(26,0,86);
  ring(f.x+32,f.y+36,24);
  for(int i=0;i<8;++i)stroke(polar(f.x+26,f.y+30,9,i/8.0f).x,polar(f.x+26,f.y+30,9,i/8.0f).y,
                              polar(f.x+26,f.y+30,13,i/8.0f).x,polar(f.x+26,f.y+30,13,i/8.0f).y);
  ring(f.x+26,f.y+30,7);
  // The cloud is drawn as one shape: every puff in black, then every puff's
  // inside in white, so the seams between puffs disappear.
  static const int8_t PUFF[][3]={{-8,4,7},{0,0,9},{9,3,7},{1,6,7}};
  for(auto& p:PUFF)fillCircle(origin+f.x+38+p[0],f.y+42+p[1]+drop,p[2]+3,BLACK);
  for(auto& p:PUFF)fillCircle(origin+f.x+38+p[0],f.y+42+p[1]+drop,p[2],WHITE);
  fillRoundRect(origin+f.x+64,f.y+12+drop,7,46,3,BLACK);
  fillRect(origin+f.x+66,f.y+16+drop,3,30,WHITE);
  fillRect(origin+f.x+66,f.y+34+drop,3,12,BLACK);
  ring(f.x+67,f.y+62,6);dot(f.x+67,f.y+62,3);
  for(int y=f.y+18;y<f.y+50;y+=8)stroke(f.x+56,y,f.x+60,y);
}

// The morning paper, standing on a stack of earlier ones: a black masthead,
// a checkered photo and its columns of type.
void newspaper(){
  shadow(68,48);
  slab(16,-4,0,100,34,8);                       // the stack, lying flat
  Pt s=project(16,-4,8);
  for(int y=s.y+3;y<s.y+8;y+=3)hair(s.x+2,y,s.x+98,y);
  slab(34,10,8,64,8,88);                        // today's, standing on it
  Pt f=project(34,10,96);
  panel(f.x+5,f.y+6,54,12,BLACK);               // the masthead
  fillRect(origin+f.x+12,f.y+11+drop,40,2,WHITE);
  stroke(f.x+5,f.y+22,f.x+58,f.y+22);
  panel(f.x+5,f.y+28,26,22,3);                  // the photo
  for(int y=f.y+30;y<f.y+50;y+=5)hair(f.x+35,y,f.x+59,y);
  for(int y=f.y+56;y<f.y+84;y+=5){hair(f.x+5,y,f.x+29,y);hair(f.x+35,y,f.x+59,y);}
}

// An open toolbox: a wrench and a screwdriver standing up out of it, the
// handle over the top, a latch on the front.
void toolbox(){
  shadow(70,46);
  // An open-ended wrench: a shaft and a ring head with its jaw cut out.
  polygon({{40,112},{42,64},{50,64},{52,112}});
  fillCircle(origin+46,58+drop,12,BLACK);fillCircle(origin+46,58+drop,8,WHITE);
  fillRect(origin+42,44+drop,9,12,WHITE);
  hair(42,56,42,44);hair(50,56,50,44);
  // Nothing may reach above the wall's top edge: the desk never clears it.
  polygon({{80,112},{88,64},{94,64},{90,112}},WHITE);
  polygon({{86,66},{84,46},{96,46},{94,66}},BLACK);
  slab(22,0,0,86,30,46);
  polygon({project(26,4,46),project(26,26,46),project(104,26,46),project(104,4,46)},BLACK);
  ink({50,104},{50,90});ink({50,90},{82,90});ink({82,90},{82,104});
  Pt f=project(22,0,46);
  panel(f.x+36,f.y+14,14,10,WHITE);dot(f.x+43,f.y+19,2);
  for(int x=f.x+8;x<f.x+80;x+=12)hair(x,f.y+34,x+6,f.y+34);
}

// Anything without an object of its own gets a compact Mac with a face.
void computer(){
  shadow(66,44);
  slab(30,30,4,58,26,96);
  Pt f=project(30,30,100);
  panel(f.x+6,f.y+8,46,44);panel(f.x+10,f.y+12,38,36,BLACK);
  panel(f.x+13,f.y+15,32,30);
  dot(f.x+22,f.y+26,2);dot(f.x+36,f.y+26,2);
  stroke(f.x+22,f.y+35,f.x+27,f.y+39);stroke(f.x+27,f.y+39,f.x+36,f.y+35);
  panel(f.x+24,f.y+66,26,4,BLACK);panel(f.x+8,f.y+66,5,5);
  slab(20,-10,0,82,40,4);
}

void object(const App* app,int center){
  origin=center-66;
  drop=SCENE_DROP;
  auto icon=app->icon;
  if(icon==iconAssistant)assistant();
  else if(icon==iconNotes)notepad();
  else if(icon==iconTetris)blocks();
  else if(icon==iconMoon)orrery();
  else if(icon==iconClock)alarmClock();
  else if(icon==iconMetronome)metronome();
  else if(icon==iconWeather)weather();
  else if(icon==iconNews)newspaper();
  else if(icon==iconSettings)toolbox();
  else computer();
}
}

namespace {
// ------------------------------------------------------------------ animation
// The settled desk is cached without its middle object. Each frame the middle
// column is put back from the cache and the object is drawn over it at its
// moment: a pendulum where it has swung to, the Moon where it has got to. The
// objects do not bounce; only their own parts move.
constexpr int16_t COL_X0 = (SCREEN_W / 2 - 88) / 8, COL_X1 = (SCREEN_W / 2 + 88 + 7) / 8;
constexpr int16_t COL_W = COL_X1 - COL_X0;            // bytes
constexpr int16_t ROW_Y0 = CONTENT_Y, ROW_Y1 = DESK_FRONT;
// On the heap rather than static: at 12 KB, malloc() puts it in PSRAM, which
// is plenty fast for a narrow column a frame and leaves 12 KB of internal RAM
// for what needs internal RAM (TLS). Allocated on the first settle; if that
// ever fails the desk simply draws still.
using Rows = uint8_t[SCREEN_W / 8];
Rows* cache = nullptr;
bool haveCache() {
  if (!cache) cache = static_cast<Rows*>(malloc(sizeof(Rows) * SCREEN_H));
  return cache != nullptr;
}

void column(Rows* from) {
  for (int16_t y = ROW_Y0; y < ROW_Y1; y++) memcpy(&Display::fb[y][COL_X0], &from[y][COL_X0], COL_W);
  Display::markRows(ROW_Y0, ROW_Y1 - 1);
}
}

namespace Desk {
bool animated = true;

void draw(uint8_t selected,int16_t offset){ drawExcept(selected,offset,false); }

void settle(uint8_t selected) {
  if (!haveCache()) { draw(selected, 0); return; }
  drawExcept(selected, 0, true);                       // the desk, the neighbours, no middle
  memcpy(cache, Display::fb, sizeof(Rows) * SCREEN_H);
  animate(selected, 0);
}

bool cached() { return cache != nullptr; }

void restore(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (!cache) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > SCREEN_W) w = SCREEN_W - x;
  if (y + h > SCREEN_H) h = SCREEN_H - y;
  if (w <= 0 || h <= 0) return;
  int16_t b0 = x >> 3, b1 = (x + w + 7) >> 3;
  for (int16_t r = y; r < y + h; r++) memcpy(&Display::fb[r][b0], &cache[r][b0], b1 - b0);
  Display::markRows(y, y + h - 1);
}

void animate(uint8_t selected, uint32_t ms) {
  if (!cache) { draw(selected, 0); return; }
  column(cache);
  animT = ms / 1000.0f;
  object(kApps[selected], SCREEN_W / 2);
  animT = -1;
}

void drawExcept(uint8_t selected,int16_t offset,bool skipMiddle){
  // The desk runs to the bottom edge; the key labels sit on it as tags.
  fillRect(0,CONTENT_Y,SCREEN_W,SCREEN_H-CONTENT_Y,WHITE);   // under the bar's shadow
  // The wall: a light grid, so white objects and black sides both stand off it.
  for(int y=CONTENT_Y+1;y<DESK_BACK+18;y+=3)
    for(int x=(y%6==1)?0:2;x<SCREEN_W;x+=4)pixel(x,y,BLACK);
  // The desk: a sparse top running to a heavy front edge.
  origin=0;drop=0;
  polygon({{-4,DESK_BACK+20},{24,DESK_BACK},{376,DESK_BACK},{404,DESK_BACK+20},
           {404,DESK_FRONT},{-4,DESK_FRONT}},2);
  // Its front edge is a 2 px rule like the top bar's, and the shadow it casts
  // on the floor fades the same way, deeper: 3 px of 75%, 3 of 50%, onto a
  // 25% floor (lighter than the shadow, or the fade would not show).
  fillRect(0,DESK_FRONT,SCREEN_W,2,BLACK);
  fillRect(0,DESK_FRONT+2,SCREEN_W,SCREEN_H-DESK_FRONT-2,WHITE);
  darken(0,DESK_FRONT+2,SCREEN_W,3,75);
  darken(0,DESK_FRONT+5,SCREEN_W,3,50);
  gray25(0,DESK_FRONT+8,SCREEN_W,SCREEN_H-DESK_FRONT-8);
  for(int k=-3;k<=3;++k){
    if(skipMiddle&&k==0)continue;
    int center=SCREEN_W/2+k*SPACING+offset;
    if(center < -80 || center > SCREEN_W+80)continue;
    int idx=((int)selected+k+kAppCount*4)%kAppCount;
    object(kApps[idx],center);
  }
}
}
