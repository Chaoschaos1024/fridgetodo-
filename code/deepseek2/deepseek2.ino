/*
  FridgeTodo_UNO_R4_WiFi_NOWEATHER.ino
  彻底删除天气功能
  修改：增加打印机 BUSY 硬件流控 (GPIO2)
  新增：蜂鸣器(GPIO5)、自锁按键(GPIO8)、RGB LED(GPIO9/10/11)
        整点报时、闹钟系统、任务LED指示
*/

#include <Arduino.h>
#include <Wire.h>
#include <WiFiS3.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <U8g2lib.h>
#include <time.h>
#include <string.h>
#include <Adafruit_Thermal.h>
#include <UTF8ToGB2312.h>

#define led 13

//修改此处
static const char WIFI_SSID[] = "你的Wi-Fi名";
static const char WIFI_PASSWORD[] = "你的Wi-Fi密码";

static const char AP_SSID[] = "FridgeTodo";
static const char AP_PASSWORD[] = "CHANGE_THIS_AP_PASSWORD";

static constexpr uint32_t PRINTER_BAUD = 57600;
static constexpr uint8_t BUTTON_PRINT_PIN = 12;
static constexpr uint8_t PRINTER_BUSY_PIN = 2;

// ===== 新增外设引脚 =====
static constexpr uint8_t BUZZER_PIN = 5;        // 有源蜂鸣器
static constexpr uint8_t BUTTON_HOURLY_PIN = 8; // 自锁按键（整点报时开关）
static constexpr uint8_t LED_R_PIN = 9;
static constexpr uint8_t LED_G_PIN = 10;
static constexpr uint8_t LED_B_PIN = 11;

static constexpr uint8_t MAX_MEMOS = 40;
static constexpr uint8_t MAX_SHOP_ITEMS = 40;
static constexpr uint8_t MAX_DAILY = 40;
static constexpr uint16_t TEXT_LEN = 128;
static constexpr uint32_t STORE_MAGIC = 0x46524434UL;
static constexpr uint16_t STORE_VERSION = 7;  // 版本升级，增加闹钟存储
static constexpr uint8_t EEPROM_DATA_ADDR = 0x53;
static constexpr uint16_t EEPROM_PAGE_SIZE = 128;
static constexpr uint8_t EEPROM_I2C_CHUNK = 28;
static constexpr uint8_t FONT_FIRST_ADDR = 0x50;
static constexpr uint32_t FONT_CHARS = 87UL * 94UL;
static constexpr uint8_t FONT_BYTES = 24;
static constexpr uint32_t FONT_SIZE = FONT_CHARS * FONT_BYTES;
static constexpr uint32_t WIFI_RETRY_MS = 15000;
static constexpr uint32_t OLED_PAGE_MS = 7000UL;
static constexpr uint32_t OLED_SCROLL_MS = 2200UL;
static constexpr uint32_t HTTP_TOTAL_BUDGET_MS = 3000;
static constexpr uint32_t HTTP_READ_BODY_MS = 4000;

// ===== 闹钟常量 =====
static constexpr uint8_t MAX_ALARMS = 10;
static constexpr uint32_t ALARM_RING_MS = 30000UL;   // 闹钟响30秒
static constexpr uint32_t HOURLY_BEEP_MS = 2000UL;   // 整点报时2秒
static constexpr uint32_t LED_BLINK_MS = 500UL;

#define OLED_RESET_PIN U8X8_PIN_NONE

U8G2_SSD1309_128X64_NONAME0_F_HW_I2C display(U8G2_R0, OLED_RESET_PIN);
WiFiServer server(80);
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 8 * 3600, 3600000);

Adafruit_Thermal printer(&Serial1, PRINTER_BUSY_PIN);
bool printerReady = false;

struct TextItem { char text[TEXT_LEN]; uint8_t done; };

// ===== 闹钟结构 =====
struct AlarmItem {
  uint8_t hour;      // 0-23
  uint8_t minute;    // 0-59
  uint8_t enabled;   // 0=禁用, 1=启用
  uint8_t triggered; // 当天是否已触发
};

struct __attribute__((packed)) AppData {
  uint8_t memoCount, shopCount, dailyCount;
  uint32_t lastResetMonday;
  uint8_t alarmCount;
  uint8_t hourlyEnabled;  // 整点报时开关状态
} app;

struct __attribute__((packed)) StoreHeader {
  uint32_t magic; uint16_t version;
  uint8_t memoCount, shopCount, dailyCount;
  uint32_t lastResetMonday; uint32_t checksum;
  uint8_t alarmCount;
  uint8_t hourlyEnabled;
};

static constexpr uint16_t STORE_RECORD_BASE = 32;
static constexpr uint16_t STORE_RECORD_SIZE = sizeof(TextItem);
static constexpr uint16_t STORE_ALARM_BASE = STORE_RECORD_BASE + (3 * 40 * STORE_RECORD_SIZE);

bool wifiConnected = false, apMode = false, oledReady = false, printerBusy = false;
unsigned long lastWifiAttempt = 0, lastWeatherAttempt = 0;
unsigned long lastOled = 0, lastHeartbeat = 0;
bool fontReady = false;
uint8_t fontGlyph[FONT_BYTES];

// ===== 蜂鸣器状态 =====
bool buzzerActive = false;
unsigned long buzzerStart = 0;
uint32_t buzzerDuration = 0;

// ===== LED 状态 =====
unsigned long lastLedBlink = 0;
bool ledBlinkState = false;

// 全局 HTTP 缓冲
char httpBody[1800];
char httpReq[200];
char httpCt[80];

// ---------------- EEPROM ----------------
uint32_t headerChecksum(const StoreHeader &h) {
  const uint8_t *p = reinterpret_cast<const uint8_t *>(&h);
  uint32_t v = 2166136261UL;
  for (size_t i = 0; i < sizeof(StoreHeader) - sizeof(uint32_t); ++i) { v ^= p[i]; v *= 16777619UL; }
  return v;
}
bool eepromWrite(uint8_t dev, uint16_t addr, const uint8_t *data, size_t len) {
  while (len) {
    size_t pageRemain = EEPROM_PAGE_SIZE - (addr % EEPROM_PAGE_SIZE);
    size_t n = len; if (n > pageRemain) n = pageRemain; if (n > EEPROM_I2C_CHUNK) n = EEPROM_I2C_CHUNK;
    Wire.beginTransmission(dev); Wire.write((uint8_t)(addr >> 8)); Wire.write((uint8_t)(addr & 0xFF));
    for (size_t i = 0; i < n; ++i) Wire.write(data[i]);
    if (Wire.endTransmission() != 0) return false;
    delay(5); addr += n; data += n; len -= n;
  }
  return true;
}
bool eepromRead(uint8_t dev, uint16_t addr, uint8_t *data, size_t len) {
  while (len) {
    size_t n = len > 28 ? 28 : len;
    Wire.beginTransmission(dev); Wire.write((uint8_t)(addr >> 8)); Wire.write((uint8_t)(addr & 0xFF));
    if (Wire.endTransmission(false) != 0) return false;
    uint8_t got = Wire.requestFrom((int)dev, (int)n); if (got != n) return false;
    for (size_t i = 0; i < n; ++i) data[i] = Wire.read();
    addr += n; data += n; len -= n;
  }
  return true;
}
uint8_t recordCount(uint8_t cat) { return cat==0?app.memoCount:(cat==1?app.shopCount:app.dailyCount); }
void setRecordCount(uint8_t cat, uint8_t c) { if(cat==0)app.memoCount=c; else if(cat==1)app.shopCount=c; else app.dailyCount=c; }
uint16_t recordAddress(uint8_t cat, uint8_t idx) { return STORE_RECORD_BASE + ((uint16_t)cat*40U+idx)*STORE_RECORD_SIZE; }
bool readRecord(uint8_t cat, uint8_t idx, TextItem &item) {
  if(cat>2||idx>=recordCount(cat))return false;
  if(!eepromRead(EEPROM_DATA_ADDR,recordAddress(cat,idx),(uint8_t*)&item,sizeof(item)))return false;
  item.text[TEXT_LEN-1]=0; return true;
}
bool writeRecord(uint8_t cat, uint8_t idx, const TextItem &item) {
  if(cat>2||idx>=40)return false;
  return eepromWrite(EEPROM_DATA_ADDR,recordAddress(cat,idx),(const uint8_t*)&item,sizeof(item));
}

// ===== 闹钟 EEPROM 读写 =====
uint16_t alarmAddress(uint8_t idx) { return STORE_ALARM_BASE + idx * sizeof(AlarmItem); }
bool readAlarm(uint8_t idx, AlarmItem &a) {
  if (idx >= MAX_ALARMS) return false;
  return eepromRead(EEPROM_DATA_ADDR, alarmAddress(idx), (uint8_t*)&a, sizeof(a));
}
bool writeAlarm(uint8_t idx, const AlarmItem &a) {
  if (idx >= MAX_ALARMS) return false;
  return eepromWrite(EEPROM_DATA_ADDR, alarmAddress(idx), (const uint8_t*)&a, sizeof(a));
}

void saveData() {
  StoreHeader h={}; h.magic=STORE_MAGIC; h.version=STORE_VERSION;
  h.memoCount=app.memoCount; h.shopCount=app.shopCount; h.dailyCount=app.dailyCount;
  h.lastResetMonday=app.lastResetMonday;
  h.alarmCount=app.alarmCount;
  h.hourlyEnabled=app.hourlyEnabled;
  h.checksum=headerChecksum(h);
  eepromWrite(EEPROM_DATA_ADDR,0,(const uint8_t*)&h,sizeof(h));
}
void loadData() {
  StoreHeader h={}; bool io=eepromRead(EEPROM_DATA_ADDR,0,(uint8_t*)&h,sizeof(h));
  bool valid=io&&h.magic==STORE_MAGIC&&h.version==STORE_VERSION
    &&h.memoCount<=MAX_MEMOS&&h.shopCount<=MAX_SHOP_ITEMS&&h.dailyCount<=MAX_DAILY
    &&h.alarmCount<=MAX_ALARMS
    &&h.checksum==headerChecksum(h);
  if(!valid){
    memset(&app,0,sizeof(app));
    app.alarmCount = 0;
    app.hourlyEnabled = 0;
    saveData();
    return;
  }
  app.memoCount=h.memoCount; app.shopCount=h.shopCount; app.dailyCount=h.dailyCount;
  app.lastResetMonday=h.lastResetMonday;
  app.alarmCount=h.alarmCount;
  app.hourlyEnabled=h.hourlyEnabled;
}
void cleanText(char *dst, const char *src, size_t cap) {
  size_t n=0;
  while(*src){ uint8_t c=(uint8_t)src[0]; if(c<0x20||c==0x7F){++src;continue;}
    size_t bytes=(c<0x80)?1:((c&0xE0)==0xC0?2:((c&0xF0)==0xE0?3:((c&0xF8)==0xF0?4:1)));
    if(n+bytes>=cap)break; bool ok=true; for(size_t i=1;i<bytes;i++)if(src[i]==0||(((uint8_t)src[i]&0xC0)!=0x80))ok=false;
    if(!ok)break; memcpy(dst+n,src,bytes); n+=bytes; src+=bytes;
  } dst[n]=0;
}
bool addRecord(uint8_t cat, const char *s) {
  uint8_t c=recordCount(cat); if(c>=40)return false;
  TextItem item={}; cleanText(item.text,s,sizeof(item.text)); if(!item.text[0])return false;
  item.done=0; if(!writeRecord(cat,c,item))return false;
  setRecordCount(cat,c+1); saveData(); return true;
}
void toggleRecord(uint8_t cat, uint8_t idx){ TextItem item; if(!readRecord(cat,idx,item))return; item.done=!item.done; if(writeRecord(cat,idx,item))saveData(); }
void eraseRecord(uint8_t cat, uint8_t idx) {
  uint8_t c=recordCount(cat); if(idx>=c)return; TextItem item;
  for(uint8_t i=idx;i+1<c;++i){ if(!readRecord(cat,i+1,item)||!writeRecord(cat,i,item))return; }
  TextItem blank={}; writeRecord(cat,c-1,blank); setRecordCount(cat,c-1); saveData();
}

// ===== 闹钟操作 =====
bool addAlarm(uint8_t hour, uint8_t minute) {
  if (app.alarmCount >= MAX_ALARMS) return false;
  AlarmItem a = { hour, minute, 1, 0 };
  if (!writeAlarm(app.alarmCount, a)) return false;
  app.alarmCount++;
  saveData();
  return true;
}
void deleteAlarm(uint8_t idx) {
  if (idx >= app.alarmCount) return;
  AlarmItem a;
  for (uint8_t i = idx; i + 1 < app.alarmCount; ++i) {
    if (!readAlarm(i + 1, a) || !writeAlarm(i, a)) return;
  }
  AlarmItem blank = {0, 0, 0, 0};
  writeAlarm(app.alarmCount - 1, blank);
  app.alarmCount--;
  saveData();
}
void toggleAlarmEnabled(uint8_t idx) {
  AlarmItem a;
  if (!readAlarm(idx, a)) return;
  a.enabled = !a.enabled;
  if (a.enabled) a.triggered = 0;
  writeAlarm(idx, a);
}

// ---------------- 字库 / 显示 ----------------
bool fontRead(uint32_t offset, uint8_t *dst, size_t len) {
  if (offset + len > FONT_SIZE) return false;
  while (len) {
    uint8_t chip = FONT_FIRST_ADDR + (offset / 65536UL);
    uint16_t mem = (uint16_t)(offset % 65536UL);
    size_t n = len; if (n > 28) n = 28;
    if (n > 65536UL - mem) n = 65536UL - mem;
    if (!eepromRead(chip, mem, dst, n)) return false;
    offset += n; dst += n; len -= n;
  }
  return true;
}
bool checkFontMarker() {
  uint8_t marker[8] = {};
  return eepromRead(0x52, 0xFFF0, marker, 8) && memcmp(marker, "FNT12X12", 8) == 0;
}
void drawGBText(int x, int y, const char *utf8, uint8_t maxLines = 2, uint8_t lineOffset = 0) {
  String gb = U2GB::from(String(utf8));
  int cx = x; uint8_t line = 0;
  for (size_t i = 0; i < gb.length();) {
    uint8_t c = (uint8_t)gb[i];
    if (c == '\n') { cx = x; line++; i++; continue; }
    int w = (c < 0x80) ? 6 : 12;
    if (cx - x + w > 128) { cx = x; line++; }
    if (line >= lineOffset && line < lineOffset + maxLines) {
      int drawY = y + (line - lineOffset) * 13;
      if (c < 0x80) {
        char a[2] = { (char)c, 0 };
        display.setFont(u8g2_font_5x8_tf);
        display.drawStr(cx, drawY + 9, a);
      } else if (i + 1 < gb.length()) {
        uint8_t lo = (uint8_t)gb[i + 1];
        if (c >= 0xA1 && c <= 0xF7 && lo >= 0xA1 && lo <= 0xFE) {
          uint32_t index = (uint32_t)(c - 0xA1) * 94UL + (lo - 0xA1);
          if (fontRead(index * FONT_BYTES, fontGlyph, FONT_BYTES))
            display.drawXBM(cx, drawY, 12, 12, fontGlyph);
        }
      }
    }
    cx += w; i += (c < 0x80) ? 1 : 2;
  }
}
void bootStatus(const char *title, const char *status) {
  if (!oledReady) return;
  display.clearBuffer();
  display.setFont(u8g2_font_6x12_tf);
  display.drawStr(0, 14, title);
  display.drawHLine(0, 18, 128);
  if (fontReady) drawGBText(0, 26, status, 2);
  else { display.setFont(u8g2_font_6x12_tf); display.drawStr(0, 34, status); }
  display.sendBuffer();
  delay(500);
}

// ---------------- 蜂鸣器 ----------------
void buzzerStart_(uint32_t durationMs) {
  digitalWrite(BUZZER_PIN, HIGH);
  buzzerActive = true;
  buzzerStart = millis();
  buzzerDuration = durationMs;
}
void buzzerStop() {
  digitalWrite(BUZZER_PIN, LOW);
  buzzerActive = false;
}
void buzzerService() {
  if (buzzerActive && (millis() - buzzerStart >= buzzerDuration)) {
    buzzerStop();
  }
}

// ---------------- 打印机 ----------------
#define BOX_EMPTY "[ ]"
#define BOX_DONE "[x]"
void printerEnterChinese() { if(!printerReady)return; Serial1.write(0x1C); Serial1.write(0x26); delay(10); }
void printerExitChinese() { if(!printerReady)return; Serial1.write(0x1C); Serial1.write(0x2E); delay(10); }
void printerTextUtf8(const char *s) {
  if(!s||!printerReady) return;
  String gb = U2GB::from(String(s));
  printerEnterChinese();
  for(size_t i=0;i<gb.length();i++) printer.write((uint8_t)gb[i]);
  printerExitChinese();
}
void pLine(const char *s){ printerTextUtf8(s); printer.println(); }
void startPrint(){ if(printerBusy||!printerReady)return; printerBusy=true; printer.setDefault(); delay(30); }
void stopPrint(uint8_t feed=4){ printer.feed(feed); delay(80); printerBusy=false; }
static void pSep(char c='-'){ char line[33]; memset(line,c,32); line[32]=0; pLine(line); }
static void pDateTime(){
  char b[32]; time_t e=timeClient.getEpochTime();
  if(e<1700000000UL)strcpy(b,"----.--.-- --:--");
  else{ struct tm*t=gmtime(&e); if(!t)strcpy(b,"----.--.-- --:--");
    else snprintf(b,sizeof(b),"%04d.%02d.%02d %02d:%02d",t->tm_year+1900,t->tm_mon+1,t->tm_mday,t->tm_hour,t->tm_min); }
  pLine(b);
}
static void pItem(uint8_t idx, bool done, const char *txt){
  char line[TEXT_LEN+24]; snprintf(line,sizeof(line),"%02u %s %s",idx,done?BOX_DONE:BOX_EMPTY,txt);
  pLine(line); pLine("");
}
static void printSection(const char *title, uint8_t cat, uint8_t n, const char *emptyText){
  printer.justify('C'); printer.boldOn(); printer.setSize('L'); pLine(title);
  printer.setSize('S'); printer.boldOff(); pDateTime(); pSep('='); printer.justify('L');
  if(!n)pLine(emptyText); uint8_t done=0;
  for(uint8_t i=0;i<n;++i){ TextItem item; if(!readRecord(cat,i,item))continue; pItem(i+1,item.done,item.text); if(item.done)++done; }
  char stat[48]; snprintf(stat,sizeof(stat),"%u ITEMS / %u DONE",n,done);
  printer.justify('C'); pSep('-'); printer.boldOn(); pLine(stat); printer.boldOff(); pSep('-');
}
void printMemos(){ startPrint(); if(!printerBusy)return; printSection("MEMO",0,app.memoCount,"No memo records"); printer.justify('C'); pLine("HAVE A NICE DAY!"); stopPrint(); }
void printShopping(){ startPrint(); if(!printerBusy)return; printSection("SHOPPING LIST",1,app.shopCount,"Shopping list is empty"); printer.justify('C'); pLine("HAVE A NICE DAY!"); stopPrint(); }
void printDaily(){ startPrint(); if(!printerBusy)return; printSection("WEEKLY TASKS",2,app.dailyCount,"No weekly tasks"); printer.justify('C'); pLine("HAVE A NICE DAY!"); stopPrint(); }
void printAll(){
  startPrint(); if(!printerBusy)return;
  printer.justify('C'); printer.boldOn(); printer.setSize('L'); pLine("HOME CONSOLE");
  printer.setSize('S'); printer.boldOff(); pDateTime(); pSep('=');
  printSection("MEMOS",0,app.memoCount,"No memo records");
  printSection("SHOPPING",1,app.shopCount,"Shopping list is empty");
  printSection("WEEKLY TASKS",2,app.dailyCount,"No weekly tasks");
  printer.justify('C'); printer.boldOn(); pLine("ALL RECORDS PRINTED"); printer.boldOff(); pLine("HAVE A NICE DAY!");
  stopPrint(6);
}
bool formValue(const char *body, const char *key, char *out, size_t cap);
void printTextFieldsFromBody(const char *body){
  startPrint(); if(!printerBusy)return;
  printer.justify('C'); pSep('-'); printer.justify('L');
  char field[401]; const char *keys[4]={"t1","t2","t3","t4"};
  for(uint8_t i=0;i<4;++i){ field[0]=0; if(formValue(body,keys[i],field,sizeof(field))&&field[0]){ pLine(field); pLine(""); } }
  printer.justify('C'); pSep('-'); pLine("HAVE A NICE DAY!"); stopPrint();
}

// ---------------- 网页工具 ----------------
int hexVal(char c){ if(c>='0'&&c<='9')return c-'0'; if(c>='a'&&c<='f')return c-'a'+10; if(c>='A'&&c<='F')return c-'A'+10; return -1; }
bool formValue(const char *body, const char *key, char *out, size_t cap){
  char k[32]; snprintf(k,sizeof(k),"%s=",key); size_t kl=strlen(k); const char *p=body;
  while(p&&*p){ const char*e=strchr(p,'&'); size_t n=e?(size_t)(e-p):strlen(p);
    if(n>=kl&&!strncmp(p,k,kl)){ const char*src=p+kl; const char*limit=p+n; size_t used=0;
      while(src<limit&&used+1<cap){ uint8_t ch; if(*src=='+'){ch=' ';++src;}
        else if(*src=='%'&&src+2<limit){int a=hexVal(src[1]),b=hexVal(src[2]); if(a>=0&&b>=0){ch=(a<<4)|b;src+=3;}else ch=*src++;}
        else ch=*src++; out[used++]=ch; } out[used]=0; return true; }
    p=e?e+1:nullptr; } if(cap)out[0]=0; return false;
}
template<typename C> bool readLine(C &c,char *buf,size_t cap,uint32_t to=2500){
  size_t n=0; unsigned long st=millis();
  while(c.connected()&&millis()-st<to){ while(c.available()){ char x=c.read(); if(x=='\r')continue;
    if(x=='\n'){buf[n]=0;return true;} if(n+1<cap)buf[n++]=x; } delay(1); }
  buf[n]=0; return n>0;
}
template<typename C> bool readHeadersEx(C &c,int &len,char *ct,size_t ctCap,bool &chunked){
  static char line[200];
  len=0; ct[0]=0; chunked=false; unsigned long st=millis();
  while(c.connected()&&millis()-st<3000){ if(!readLine(c,line,sizeof(line)))return false;
    if(!line[0])return true;
    if(!strncasecmp(line,"Content-Length:",15))len=atoi(line+15);
    if(!strncasecmp(line,"Content-Type:",13)){const char*p=line+13; while(*p==' ')p++; strncpy(ct,p,ctCap-1); ct[ctCap-1]=0;}
    if(!strncasecmp(line,"Transfer-Encoding:",18)&&strstr(line,"chunked"))chunked=true; }
  return false;
}
bool readBody(WiFiClient &c,char *buf,size_t cap,int len){
  if(len<0)return false; if(len==0){buf[0]=0;return true;} if((size_t)len>=cap)return false;
  size_t n=0; unsigned long st=millis();
  while(n<(size_t)len&&c.connected()&&millis()-st<HTTP_READ_BODY_MS){
    while(c.available()&&n<(size_t)len)buf[n++]=c.read();
    if(n<(size_t)len)delay(2);
  }
  buf[n]=0; return n==(size_t)len;
}
void response(WiFiClient &c,int code,const char*status,const char*type){
  if(!c.connected())return;
  c.print(F("HTTP/1.1 ")); c.print(code); c.print(' '); c.println(status);
  c.print(F("Content-Type: ")); c.println(type);
  c.println(F("Connection: close")); c.println(F("Cache-Control: no-store")); c.println();
}
void redirect(WiFiClient &c){
  if(!c.connected())return;
  c.print(F("HTTP/1.1 303 See Other\r\nLocation: /\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"));
  c.flush(); delay(10);
}

// ---------------- 网页 ----------------
const char PAGE[] PROGMEM = R"HTML(
<!doctype html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>HOME CONSOLE</title>
<style>
*{box-sizing:border-box}body{margin:0;padding:16px;background:#eef2f5;color:#202833;font:15px system-ui,"Microsoft YaHei",sans-serif}
h1{margin:0 0 12px;font-size:22px}.grid{display:grid;grid-template-columns:repeat(3,1fr);gap:12px}
@media(max-width:800px){.grid{grid-template-columns:1fr}}
.card{background:#fff;border-radius:12px;padding:14px;box-shadow:0 2px 8px #172b3a12}
h2{font-size:17px;margin:0 0 10px}.row{display:flex;gap:6px;margin:8px 0}
input,textarea{width:100%;padding:9px;border:1px solid #cbd3dc;border-radius:8px;font:inherit}
button{border:0;border-radius:8px;background:#1769d2;color:white;padding:9px 12px;font:inherit;cursor:pointer}
.gray{background:#66717d}.red{background:#c13b3b}
.item{display:flex;gap:6px;align-items:center;padding:7px 0;border-bottom:1px solid #edf0f2;overflow-wrap:anywhere}
.item .txt{flex:1;min-width:0}.done{text-decoration:line-through;color:#929aa3}
.printgrid{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
.alarm-item{display:flex;gap:8px;align-items:center;padding:7px 0;border-bottom:1px solid #edf0f2}
.alarm-time{font-weight:bold;font-size:16px;min-width:60px}
</style></head><body><h1>HOME CONSOLE · 家庭信息终端</h1>
<section class="card"><h2>一键打印</h2>
<form method="post" action="/print/all" onsubmit="return doPost(event,this,'/print/all',{})"><button>打印全部记录</button></form></section>
<div class="grid">
<section class="card"><h2>备忘录</h2>
<form class="row" method="post" action="/memo/add" onsubmit="return doPost(event,this,'/memo/add',{text:this.text.value})">
<input name="text" maxlength="120" placeholder="添加备忘录" required><button>添加</button></form>
<div id="memos"></div>
<form method="post" action="/print/memos" onsubmit="return doPost(event,this,'/print/memos',{})"><button class="gray">打印备忘录</button></form></section>
<section class="card"><h2>购物清单</h2>
<form class="row" method="post" action="/shop/add" onsubmit="return doPost(event,this,'/shop/add',{text:this.text.value})">
<input name="text" maxlength="120" placeholder="要买什么" required><button>添加</button></form>
<div id="shops"></div>
<form method="post" action="/print/shop" onsubmit="return doPost(event,this,'/print/shop',{})"><button class="gray">打印购物清单</button></form></section>
<section class="card"><h2>每周任务</h2>
<form class="row" method="post" action="/daily/add" onsubmit="return doPost(event,this,'/daily/add',{text:this.text.value})">
<input name="text" maxlength="120" placeholder="添加每周任务" required><button>添加</button></form>
<div id="daily"></div>
<form method="post" action="/print/daily" onsubmit="return doPost(event,this,'/print/daily',{})"><button class="gray">打印每周任务</button></form></section>
</div>
<section class="card" style="margin-top:12px"><h2>闹钟设置（最多10组）</h2>
<form class="row" method="post" action="/alarm/add" onsubmit="return doPost(event,this,'/alarm/add',{h:this.h.value,m:this.m.value})">
<input name="h" type="number" min="0" max="23" placeholder="时" style="width:80px" required>
<input name="m" type="number" min="0" max="59" placeholder="分" style="width:80px" required>
<button>添加闹钟</button></form>
<div id="alarms"></div></section>
<section class="card" style="margin-top:12px"><h2>文本打印</h2>
<form method="post" action="/print/text" onsubmit="return doPost(event,this,'/print/text',{t1:this.t1.value,t2:this.t2.value,t3:this.t3.value,t4:this.t4.value})">
<div class="printgrid">
<textarea name="t1" maxlength="400" placeholder="第一段（可多行）"></textarea>
<textarea name="t2" maxlength="400" placeholder="第二段（可多行）"></textarea>
<textarea name="t3" maxlength="400" placeholder="第三段（可多行）"></textarea>
<textarea name="t4" maxlength="400" placeholder="第四段（可多行）"></textarea>
</div><p><button>打印文本</button></p></form></section>
<script>
function doPost(ev,form,url,data){ev.preventDefault();ev.stopPropagation();post(url,data).then(()=>refresh()).catch(e=>alert('失败：'+e.message));return false}
async function post(url,data){let r=await fetch(url,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(data)});if(!r.ok)throw Error('HTTP '+r.status)}
async function refresh(){try{let r=await fetch('/api/data',{cache:'no-store'});if(!r.ok)throw Error('HTTP '+r.status);let d=await r.json();
let m=document.getElementById('memos');m.innerHTML='';if(Array.isArray(d.memos))d.memos.forEach((x,i)=>m.appendChild(mk(x.text,x.done,'/memo/toggle','/memo/delete',i)));
let s=document.getElementById('shops');s.innerHTML='';if(Array.isArray(d.shopping))d.shopping.forEach((x,i)=>s.appendChild(mk(x.text,x.done,'/shop/toggle','/shop/delete',i)));
let w=document.getElementById('daily');w.innerHTML='';if(Array.isArray(d.daily))d.daily.forEach((x,i)=>w.appendChild(mk(x.text,x.done,'/daily/toggle','/daily/delete',i)));
let a=document.getElementById('alarms');a.innerHTML='';if(Array.isArray(d.alarms))d.alarms.forEach((x,i)=>{
  let div=document.createElement('div');div.className='alarm-item';
  let sp=document.createElement('span');sp.className='alarm-time';sp.textContent=String(x.hour).padStart(2,'0')+':'+String(x.minute).padStart(2,'0');
  div.appendChild(sp);
  let st=document.createElement('span');st.style.flex='1';st.textContent=x.enabled?'已启用':'已禁用';st.style.color=x.enabled?'#1769d2':'#929aa3';
  div.appendChild(st);
  let b=document.createElement('button');b.type='button';b.className='gray';b.textContent=x.enabled?'禁用':'启用';
  b.onclick=()=>{post('/alarm/toggle',{i:i}).then(refresh).catch(e=>alert('失败：'+e.message))};div.appendChild(b);
  let xbtn=document.createElement('button');xbtn.type='button';xbtn.className='red';xbtn.textContent='删除';
  xbtn.onclick=()=>{if(!confirm('确定删除？'))return;post('/alarm/delete',{i:i}).then(refresh).catch(e=>alert('删除失败：'+e.message))};div.appendChild(xbtn);
  a.appendChild(div);
});
}catch(e){console.error(e)}}
function mk(t,d,tg,dl,id){let div=document.createElement('div');div.className='item';
let sp=document.createElement('span');sp.className='txt'+(d?' done':'');sp.textContent=(d?'✓ ':'□ ')+t;div.appendChild(sp);
let b=document.createElement('button');b.type='button';b.className='gray';b.textContent=d?'恢复':'完成';
b.onclick=()=>{post(tg,{i:id}).then(refresh).catch(e=>alert('失败：'+e.message))};div.appendChild(b);
let x=document.createElement('button');x.type='button';x.className='red';x.textContent='删除';
x.onclick=()=>{if(!confirm('确定删除？'))return;post(dl,{i:id}).then(refresh).catch(e=>alert('删除失败：'+e.message))};div.appendChild(x);return div}
refresh();setInterval(refresh,30000);
</script></body></html>
)HTML";

void sendHome(WiFiClient &c){
  if(!c.connected())return;
  response(c,200,"OK","text/html; charset=utf-8");
  size_t len=strlen_P(PAGE); const uint8_t*p=(const uint8_t*)PAGE; size_t sent=0;
  unsigned long st=millis();
  while(sent<len&&c.connected()&&millis()-st<HTTP_TOTAL_BUDGET_MS){
    size_t n=c.write(p+sent, len-sent>256?256:len-sent);
    if(n==0){delay(1);continue;} sent+=n;
  }
  c.flush(); delay(10);
}
void jsonEscapeTo(WiFiClient &c, const char *s) {
  c.print('"');
  while (*s) {
    uint8_t ch = (uint8_t)*s++;
    if (ch == '"' || ch == '\\') { c.print('\\'); c.write(ch); }
    else if (ch == '\n') c.print(F("\\n"));
    else if (ch == '\r') c.print(F("\\r"));
    else if (ch == '\t') c.print(F("\\t"));
    else if (ch < 0x20) c.print(' ');
    else c.write(ch);
  }
  c.print('"');
}
void sendJsonData(WiFiClient &c){
  if(!c.connected())return;
  c.print(F("HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n"));
  const char*keys[3]={"memos","shopping","daily"};
  c.print('{');
  unsigned long st = millis();
  for(uint8_t cat=0;cat<3;++cat){
    if(!c.connected() || millis()-st > HTTP_TOTAL_BUDGET_MS) break;
    if(cat) c.print(',');
    c.print('"'); c.print(keys[cat]); c.print(F("\":["));
    uint8_t cnt=recordCount(cat); uint8_t em=0;
    for(uint8_t i=0;i<cnt;++i){
      if(!c.connected() || millis()-st > HTTP_TOTAL_BUDGET_MS) break;
      TextItem item; if(!readRecord(cat,i,item))continue;
      if(em++) c.print(',');
      c.print(F("{\"text\":")); jsonEscapeTo(c,item.text);
      c.print(F(",\"done\":")); c.print(item.done?F("true"):F("false")); c.print('}');
    }
    c.print(']');
  }
  // 闹钟数据
  c.print(F(",\"alarms\":["));
  uint8_t em = 0;
  for (uint8_t i = 0; i < app.alarmCount; ++i) {
    AlarmItem a;
    if (!readAlarm(i, a)) continue;
    if (em++) c.print(',');
    c.print(F("{\"hour\":")); c.print(a.hour);
    c.print(F(",\"minute\":")); c.print(a.minute);
    c.print(F(",\"enabled\":")); c.print(a.enabled ? F("true") : F("false"));
    c.print('}');
  }
  c.print(']');
  c.print('}');
  c.flush();
}

// ---------------- HTTP 路由 ----------------
void handleClient(){
  WiFiClient c=server.available(); if(!c)return;
  if(WiFi.status()!=WL_CONNECTED&&!apMode){c.stop();return;}
  unsigned long reqStart = millis();
  httpReq[0]=0; httpCt[0]=0;
  if(!readLine(c,httpReq,sizeof(httpReq),1000)){c.stop();return;}
  char method[8]={},path[120]={}; sscanf(httpReq,"%7s %119s",method,path);
  char*q=strchr(path,'?'); if(q)*q=0;
  int len=0; bool chunked=false;
  if(!readHeadersEx(c,len,httpCt,sizeof(httpCt),chunked)){c.stop();return;}
  if(chunked){ response(c,411,"Length Required","text/plain"); c.print("chunked"); c.stop(); return; }
  if(!strcmp(method,"GET") && !strcmp(path,"/")){ sendHome(c); }
  else if(!strcmp(method,"GET") && !strcmp(path,"/api/data")){ sendJsonData(c); }
  else if(!strcmp(method,"POST")){
    memset(httpBody,0,sizeof(httpBody));
    if(!readBody(c,httpBody,sizeof(httpBody),len)){ response(c,413,"Too Large","text/plain"); c.print("too large"); }
    else{
      char v[TEXT_LEN]={},idx[16]={};
      if(!strcmp(path,"/memo/add")){ if(formValue(httpBody,"text",v,sizeof(v)))addRecord(0,v); }
      else if(!strcmp(path,"/memo/toggle")||!strcmp(path,"/memo/delete")){
        if(formValue(httpBody,"i",idx,sizeof(idx))){int i=atoi(idx); if(!strcmp(path,"/memo/toggle"))toggleRecord(0,i); else eraseRecord(0,i);} }
      else if(!strcmp(path,"/shop/add")){ if(formValue(httpBody,"text",v,sizeof(v)))addRecord(1,v); }
      else if(!strcmp(path,"/shop/toggle")||!strcmp(path,"/shop/delete")){
        if(formValue(httpBody,"i",idx,sizeof(idx))){int i=atoi(idx); if(!strcmp(path,"/shop/toggle"))toggleRecord(1,i); else eraseRecord(1,i);} }
      else if(!strcmp(path,"/daily/add")){ if(formValue(httpBody,"text",v,sizeof(v)))addRecord(2,v); }
      else if(!strcmp(path,"/daily/toggle")||!strcmp(path,"/daily/delete")){
        if(formValue(httpBody,"i",idx,sizeof(idx))){int i=atoi(idx); if(!strcmp(path,"/daily/toggle"))toggleRecord(2,i); else eraseRecord(2,i);} }
      // 闹钟路由
      else if(!strcmp(path,"/alarm/add")){
        char hs[8]={},ms[8]={};
        if(formValue(httpBody,"h",hs,sizeof(hs)) && formValue(httpBody,"m",ms,sizeof(ms))){
          int hh=atoi(hs), mm=atoi(ms);
          if(hh>=0&&hh<=23&&mm>=0&&mm<=59) addAlarm((uint8_t)hh,(uint8_t)mm);
        }
      }
      else if(!strcmp(path,"/alarm/toggle")){
        if(formValue(httpBody,"i",idx,sizeof(idx))) toggleAlarmEnabled((uint8_t)atoi(idx));
      }
      else if(!strcmp(path,"/alarm/delete")){
        if(formValue(httpBody,"i",idx,sizeof(idx))) deleteAlarm((uint8_t)atoi(idx));
      }
      else if(!strcmp(path,"/print/text")){ printTextFieldsFromBody(httpBody); }
      else if(!strcmp(path,"/print/shop"))printShopping();
      else if(!strcmp(path,"/print/memos"))printMemos();
      else if(!strcmp(path,"/print/daily"))printDaily();
      else if(!strcmp(path,"/print/all"))printAll();
      redirect(c);
    }
  } else { response(c,404,"Not Found","text/plain"); c.print("not found"); }
  if(millis()-reqStart > HTTP_TOTAL_BUDGET_MS) Serial.println(F("[HTTP] budget exceeded"));
  c.flush(); delay(10); c.stop();
}

// ---------------- WiFi ----------------
void startNetwork(){
  WiFi.setTimeout(0);
  int st=WiFi.status();
  if(st==WL_NO_MODULE){ wifiConnected=false; apMode=false; return; }
  if(strlen(WIFI_SSID)) WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
}
void maintainNetwork(){
  static unsigned long lastCheck=0;
  if(apMode)return;
  if(WiFi.status()==WL_CONNECTED){ if(!wifiConnected){ server.begin(); } wifiConnected=true; return; }
  if(wifiConnected){ wifiConnected=false; }
  if(millis()-lastCheck>10000){ lastCheck=millis();
    if(WiFi.status()!=WL_CONNECTED){ WiFi.disconnect(); WiFi.begin(WIFI_SSID,WIFI_PASSWORD); }
  }
}

// ---------------- 时间 ----------------
uint32_t mondayKey(time_t epoch){
  struct tm*t=gmtime(&epoch); if(!t)return 0; int d=(t->tm_wday+6)%7;
  time_t mon=epoch-(time_t)d*86400-(t->tm_hour*3600+t->tm_min*60+t->tm_sec);
  struct tm*m=gmtime(&mon); if(!m)return 0;
  return (m->tm_year+1900)*10000+(m->tm_mon+1)*100+m->tm_mday;
}
void checkWeeklyReset(){
  if(timeClient.getEpochTime()<1700000000UL)return;
  uint32_t k=mondayKey((time_t)timeClient.getEpochTime());
  if(k&&k!=app.lastResetMonday){
    for(uint8_t i=0;i<app.dailyCount;i++){ TextItem item; if(readRecord(2,i,item)&&item.done){item.done=0;writeRecord(2,i,item);} }
    app.lastResetMonday=k; saveData();
  }
}

// ===== 整点报时与闹钟检查 =====
void checkHourlyChime() {
  if (!app.hourlyEnabled) return;
  time_t e = timeClient.getEpochTime();
  if (e < 1700000000UL) return;
  struct tm *t = gmtime(&e);
  if (!t) return;
  // 只在整点 00 分且秒数 < 5 时触发一次
  static int lastChimeHour = -1;
  if (t->tm_min == 0 && t->tm_sec < 5) {
    if (lastChimeHour != t->tm_hour) {
      lastChimeHour = t->tm_hour;
      Serial.println(F("[CHIME] hourly beep"));
      buzzerStart_(HOURLY_BEEP_MS);
    }
  }
}

void checkAlarms() {
  time_t e = timeClient.getEpochTime();
  if (e < 1700000000UL) return;
  struct tm *t = gmtime(&e);
  if (!t) return;

  static int lastAlarmDay = -1;
  int today = t->tm_year * 1000 + t->tm_yday;
  // 新的一天清除 triggered 标志
  if (today != lastAlarmDay) {
    lastAlarmDay = today;
    for (uint8_t i = 0; i < app.alarmCount; ++i) {
      AlarmItem a;
      if (readAlarm(i, a) && a.triggered) {
        a.triggered = 0;
        writeAlarm(i, a);
      }
    }
  }

  for (uint8_t i = 0; i < app.alarmCount; ++i) {
    AlarmItem a;
    if (!readAlarm(i, a)) continue;
    if (!a.enabled || a.triggered) continue;
    if (t->tm_hour == a.hour && t->tm_min == a.minute) {
      Serial.print(F("[ALARM] ring ")); Serial.print(i);
      Serial.print(' '); Serial.print(a.hour); Serial.print(':'); Serial.println(a.minute);
      buzzerStart_(ALARM_RING_MS);
      a.triggered = 1;
      writeAlarm(i, a);
    }
  }
}

// ===== 自锁按键读取（整点报时开关） =====
void checkHourlyButton() {
  static bool lastState = HIGH;
  static unsigned long changedAt = 0;
  bool reading = digitalRead(BUTTON_HOURLY_PIN);
  if (reading != lastState) {
    lastState = reading;
    changedAt = millis();
  }
  if (millis() - changedAt > 50) {
    // 自锁按键：按下为 LOW（上拉），松开为 HIGH
    // 自锁开关状态 = 当前电平
    uint8_t newState = (reading == LOW) ? 1 : 0;
    if (newState != app.hourlyEnabled) {
      app.hourlyEnabled = newState;
      saveData();
      Serial.print(F("[HOURLY] ")); Serial.println(app.hourlyEnabled ? "ON" : "OFF");
    }
  }
}


// ---------------- OLED ----------------
uint8_t activeCategory = 0, activeItem = 0, activeLineOffset = 0;
unsigned long lastPageChange = 0, lastItemScroll = 0;
uint8_t wrappedLineCount(const char *utf8) {
  String gb = U2GB::from(String(utf8));
  int x = 0; uint8_t lines = 1;
  for (size_t i = 0; i < gb.length();) {
    uint8_t c = (uint8_t)gb[i];
    int w = (c < 0x80) ? 6 : 12;
    if (c == '\n') { x = 0; lines++; i++; continue; }
    if (x + w > 128) { x = 0; lines++; }
    x += w; i += (c < 0x80) ? 1 : 2;
  }
  return lines;
}
void drawOLED(){
  if(!oledReady)return;
  unsigned long now=millis(); if(now-lastOled<250)return; lastOled=now;
  if (now - lastPageChange > OLED_PAGE_MS) {
    activeCategory = (activeCategory + 1) % 3;
    activeItem = 0; activeLineOffset = 0;
    lastPageChange = now;
  }
  uint8_t count = recordCount(activeCategory);
  if (count && activeItem >= count) activeItem = 0;
  if (now - lastItemScroll > OLED_SCROLL_MS) {
    lastItemScroll = now;
    if (count) {
      TextItem item; uint8_t lines = 1;
      if (readRecord(activeCategory, activeItem, item)) lines = wrappedLineCount(item.text);
      if (activeLineOffset + 2 < lines) activeLineOffset += 2;
      else { activeItem = (activeItem + 1) % count; activeLineOffset = 0; }
    }
  }
  display.clearBuffer();
  display.setFont(u8g2_font_5x8_tf);
  display.drawStr(0, 8, "HOME CONSOLE");
  char ipline[32];
  if (wifiConnected) { IPAddress ip = WiFi.localIP(); snprintf(ipline, sizeof(ipline), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]); }
  else strcpy(ipline, "WIFI OFFLINE");
  display.setFont(u8g2_font_4x6_tf); display.drawStr(68, 8, ipline);
  display.setFont(u8g2_font_5x8_tf); display.drawHLine(0, 11, 128);
  const char *heading = activeCategory == 0 ? "MEMO" : (activeCategory == 1 ? "SHOPPING" : "WEEKLY TASK");
  display.drawStr(0, 21, heading);
  char stat[24]; snprintf(stat, sizeof(stat), "%u / %u", count ? activeItem + 1 : 0, count);
  display.drawStr(91, 21, stat);
  display.drawHLine(0, 23, 128);
  if (!fontReady) {
    display.drawStr(0, 40, "FONT NOT INSTALLED");
    display.drawStr(0, 53, "Run Font Burner first");
  } else if (!count) {
    drawGBText(0, 32, activeCategory == 0 ? "暂无备忘录" : (activeCategory == 1 ? "购物清单为空" : "暂无每周任务"), 2);
  } else {
    TextItem item;
    if (readRecord(activeCategory, activeItem, item)) {
      char line[TEXT_LEN + 8];
      snprintf(line, sizeof(line), "%s%s", item.done ? "[x] " : "[ ] ", item.text);
      drawGBText(0, 29, line, 2, activeLineOffset);
    } else display.drawStr(0, 40, "EEPROM READ ERROR");
  }
  display.setFont(u8g2_font_5x8_tf);
  char timeLine[24];
  time_t e = timeClient.getEpochTime();
  if (e < 1700000000UL) strcpy(timeLine, "NTP OFFLINE");
  else {
    struct tm *t = gmtime(&e);
    if (!t) strcpy(timeLine, "NTP OFFLINE");
    else snprintf(timeLine, sizeof(timeLine), "%02d:%02d  %02d/%02d", t->tm_hour, t->tm_min, t->tm_mon + 1, t->tm_mday);
  }
  display.drawStr(0, 63, timeLine);
  display.sendBuffer();
}
// ===== RGB LED 控制 =====
void setLedColor(bool r, bool g, bool b) {
  digitalWrite(LED_R_PIN, r ? HIGH : LOW);
  digitalWrite(LED_G_PIN, g ? HIGH : LOW);
  digitalWrite(LED_B_PIN, b ? HIGH : LOW);
}

void updateLedByCategory() {
  unsigned long now = millis();
  if (now - lastLedBlink >= LED_BLINK_MS) {
    lastLedBlink = now;
    ledBlinkState = !ledBlinkState;
  }
  // 根据当前屏幕显示的任务类别决定 LED 颜色
  // 备忘录(0) -> 红色, 购物(1) -> 绿色, 每周任务(2) -> 蓝色
  bool hasTask = (recordCount(activeCategory) > 0);
  if (!hasTask) {
    setLedColor(false, false, false);
    return;
  }
  if (ledBlinkState) {
    switch (activeCategory) {
      case 0: setLedColor(true, false, false); break;  // 红
      case 1: setLedColor(false, true, false); break;  // 绿
      case 2: setLedColor(false, false, true); break;  // 蓝
    }
  } else {
    setLedColor(false, false, false);
  }
}


// ---------------- 按键 ----------------
void printButtonService() {
  static bool lastReading = HIGH, stableState = HIGH;
  static unsigned long changedAt = 0;
  bool reading = digitalRead(BUTTON_PRINT_PIN);
  if (reading != lastReading) { lastReading = reading; changedAt = millis(); }
  if (millis() - changedAt > 35 && reading != stableState) {
    stableState = reading;
    if (stableState == LOW) { Serial.println(F("[BUTTON] print all")); printAll(); }
  }
}

// ---------------- setup / loop ----------------
void setup(){
  pinMode(led,OUTPUT); digitalWrite(led,HIGH);
  Serial.begin(115200); delay(500);
  pinMode(BUTTON_PRINT_PIN,INPUT_PULLUP);
  pinMode(PRINTER_BUSY_PIN, INPUT_PULLUP);

  // ===== 新增外设初始化 =====
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  pinMode(BUTTON_HOURLY_PIN, INPUT_PULLUP);
  pinMode(LED_R_PIN, OUTPUT);
  pinMode(LED_G_PIN, OUTPUT);
  pinMode(LED_B_PIN, OUTPUT);
  digitalWrite(LED_R_PIN, LOW);
  digitalWrite(LED_G_PIN, LOW);
  digitalWrite(LED_B_PIN, LOW);

  Wire.begin(); Wire.setClock(100000);
  display.begin(); display.setContrast(200);
  oledReady = true;
  fontReady = checkFontMarker();
  bootStatus("BOOTING", fontReady ? "字库已就绪" : "字库未安装");
  loadData();
  // 读取自锁按键初始状态
  app.hourlyEnabled = (digitalRead(BUTTON_HOURLY_PIN) == LOW) ? 1 : 0;
  saveData();
  bootStatus("STORAGE", "记录已加载");
  Serial1.begin(PRINTER_BAUD); delay(150);
  printer.begin(); printerReady=true;
  bootStatus("PRINTER", "打印机已就绪");
  bootStatus("WIFI", "正在连接...");
  startNetwork();
  unsigned long st = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - st < 8000) { delay(100); }
  if (WiFi.status() == WL_CONNECTED) { wifiConnected = true; server.begin(); bootStatus("WIFI", "已连接"); }
  else bootStatus("WIFI", "连接失败");
  if (wifiConnected) {
    bootStatus("NTP", "正在校时...");
    timeClient.begin(); timeClient.update();
    bootStatus("NTP", timeClient.getEpochTime() > 1700000000UL ? "时间已同步" : "校时失败");
  }
  bootStatus("READY", "系统就绪");
  delay(600);
  Wire.setClock(400000);
  lastPageChange = millis(); lastItemScroll = millis();
  lastHeartbeat = millis();
}
void loop(){
  digitalWrite(led,!digitalRead(led));
  handleClient();
  maintainNetwork();
  printButtonService();
  checkHourlyButton();
  buzzerService();
  if(wifiConnected&&!apMode){
    timeClient.update();
    checkWeeklyReset();
    checkHourlyChime();
    checkAlarms();
  }
  drawOLED();
  updateLedByCategory();
  if(millis()-lastHeartbeat>5000){ lastHeartbeat=millis();
    Serial.print(F("[HB] wifi=")); Serial.print(wifiConnected?1:0);
    Serial.print(F(" M=")); Serial.print(app.memoCount);
    Serial.print(F(" S=")); Serial.print(app.shopCount);
    Serial.print(F(" W=")); Serial.print(app.dailyCount);
    Serial.print(F(" A=")); Serial.print(app.alarmCount);
    Serial.print(F(" font=")); Serial.println(fontReady?1:0);
  }
}