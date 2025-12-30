/*
======================================================
CEAS INDUSTRIAL 6 DIGITI 7-SEG
ESP8266 (Wemos D1) + 2x TPIC6B595 + DHT22
Functii complete:
- Ora HHMMSS (slide-up)
- Data DDMMYY (scroll stanga)
- IP la pornire
- WiFiManager
- NTP + DST Europa
- Meteo Open-Meteo
- DHT22 (T+H)
- Auto-dimming zi/noapte
- Web API configurabil
- OTA update
- Font complet litere + simboluri
======================================================
*/

#include <ESP8266WiFi.h>
#include <WiFiManager.h>
#include <ESP8266WebServer.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <LittleFS.h>
#include <ESP8266HTTPClient.h>
#include <DHT.h>
#include <ArduinoOTA.h>
#include <time.h>

// ================= PINOUT =====================
#define PIN_SER    D7
#define PIN_SRCLK  D5
#define PIN_RCLK   D6
#define PIN_OE     D2
#define DHTPIN     D3
#define DHTTYPE    DHT22

// ================= CONFIG =====================
struct Config {
  bool showTime = true;
  bool showDate = true;
  bool showWeather = true;
  bool showDHT = true;

  uint16_t tTime = 10;
  uint16_t tDate = 4;
  uint16_t tWeather = 4;
  uint16_t tDHT = 4;

  uint8_t dayBrightness = 220;
  uint8_t nightBrightness = 60;
  uint8_t nightStart = 22;
  uint8_t nightEnd = 6;

  float lat = 44.43;
  float lon = 26.10;
};
Config cfg;
#define CFG_FILE "/config.bin"

// ================= GLOBAL =====================
enum DisplayMode { MODE_TIME, MODE_DATE, MODE_WEATHER, MODE_DHT };
DisplayMode mode = MODE_TIME;
unsigned long modeTimer = 0;

ESP8266WebServer server(80);
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 0);
DHT dht(DHTPIN, DHTTYPE);

float dhtTemp = 0, dhtHum = 0, meteoTemp = 0;
unsigned long lastDHT = 0, lastWeather = 0;

// ================= SEGMENT MAP =================
#define SEG_A 0x01
#define SEG_B 0x02
#define SEG_C 0x04
#define SEG_D 0x08
#define SEG_E 0x10
#define SEG_F 0x20
#define SEG_G 0x40
#define SEG_DP 0x80

const uint8_t fontDigit[10] = {
  SEG_A|SEG_B|SEG_C|SEG_D|SEG_E|SEG_F,
  SEG_B|SEG_C,
  SEG_A|SEG_B|SEG_D|SEG_E|SEG_G,
  SEG_A|SEG_B|SEG_C|SEG_D|SEG_G,
  SEG_B|SEG_C|SEG_F|SEG_G,
  SEG_A|SEG_C|SEG_D|SEG_F|SEG_G,
  SEG_A|SEG_C|SEG_D|SEG_E|SEG_F|SEG_G,
  SEG_A|SEG_B|SEG_C,
  SEG_A|SEG_B|SEG_C|SEG_D|SEG_E|SEG_F|SEG_G,
  SEG_A|SEG_B|SEG_C|SEG_D|SEG_F|SEG_G
};

// ================= FONT LITERE =================
uint8_t fontChar(char c){
  switch(c){
    case 'I': return SEG_B|SEG_C;
    case 'P': return SEG_A|SEG_B|SEG_E|SEG_F|SEG_G;
    case 'C': return SEG_A|SEG_D|SEG_E|SEG_F;
    case 'E': return SEG_A|SEG_D|SEG_E|SEG_F|SEG_G;
    case 'H': return SEG_B|SEG_C|SEG_E|SEG_F|SEG_G;
    case 'L': return SEG_D|SEG_E|SEG_F;
    case 'O': return SEG_A|SEG_B|SEG_C|SEG_D|SEG_E|SEG_F;
    case 'r': return SEG_E|SEG_G;
    case '-': return SEG_G;
    case '%': return SEG_A|SEG_F|SEG_G|SEG_C|SEG_D;
    case '°': return SEG_A|SEG_B|SEG_F|SEG_G;
    case ' ': return 0;
    default: return 0;
  }
}

// ================= TPIC6B595 =====================
void tpicWrite16(uint16_t v){
  digitalWrite(PIN_RCLK, LOW);
  for(int i=15;i>=0;i--){
    digitalWrite(PIN_SRCLK, LOW);
    digitalWrite(PIN_SER,(v>>i)&1);
    digitalWrite(PIN_SRCLK, HIGH);
  }
  digitalWrite(PIN_RCLK,HIGH);
}

// ================= DISPLAY =====================
uint8_t dispBuf[6]={0};
uint8_t targetBuf[6]={0};
uint8_t oldBuf[6]={0};
uint8_t curDigit=0;
unsigned long lastMux=0;
bool animating=false;
unsigned long lastAnim=0;

uint16_t makeFrame(uint8_t d,uint8_t s){
  uint16_t f=0xFFFF;
  f&=~s;
  f&=~(1<<(15-d));
  return f;
}

void refreshDisplay(){
  if(micros()-lastMux<1000) return;
  lastMux=micros();
  uint8_t v=dispBuf[curDigit];
  uint8_t seg=(v<=9)?fontDigit[v]:fontChar((char)v);
  tpicWrite16(makeFrame(curDigit,seg));
  curDigit=(curDigit+1)%6;
}

void startSlide(uint8_t b[6]){
  memcpy(oldBuf,dispBuf,6);
  memcpy(targetBuf,b,6);
  animating=true;
}

void updateSlide(){
  if(!animating||millis()-lastAnim<40) return;
  lastAnim=millis();
  bool done=true;
  for(int i=0;i<6;i++){
    if(oldBuf[i]!=targetBuf[i]){
      oldBuf[i]=(oldBuf[i]+1)%10;
      done=false;
    }
  }
  memcpy(dispBuf,oldBuf,6);
  if(done) animating=false;
}

// ================= SCROLL TEXT =====================
String scrollText="";
int scrollIdx=0;
bool scrolling=false;
unsigned long lastScroll=0;

void startScroll(String s){
  scrollText=s+"      ";
  scrollIdx=0;
  scrolling=true;
}

void updateScroll(){
  if(!scrolling||millis()-lastScroll<300) return;
  lastScroll=millis();
  for(int i=0;i<6;i++){
    char c=scrollText.charAt(scrollIdx+i);
    if(c>='0'&&c<='9') dispBuf[i]=c-'0';
    else dispBuf[i]=c;
  }
  scrollIdx++;
  if(scrollIdx>scrollText.length()-6) scrolling=false;
}

// ================= DST =====================
bool isDST(time_t t){
  struct tm *x=gmtime(&t);
  int m=x->tm_mon+1,d=x->tm_mday,w=x->tm_wday;
  if(m<3||m>10) return false;
  if(m>3&&m<10) return true;
  int ls=d-w;
  return (m==3)?ls>=25:ls<25;
}

// ================= DIMMING =====================
void applyDimming(){
  time_t now=timeClient.getEpochTime();
  struct tm *t=localtime(&now);
  bool night=(t->tm_hour>=cfg.nightStart||t->tm_hour<cfg.nightEnd);
  analogWrite(PIN_OE,255-(night?cfg.nightBrightness:cfg.dayBrightness));
}

// ================= WEATHER =====================
void updateWeather(){
  if(millis()-lastWeather<300000) return;
  lastWeather=millis();
  if(WiFi.status()!=WL_CONNECTED) return;

  WiFiClient client;
  HTTPClient http;
  String url="http://api.open-meteo.com/v1/forecast?latitude="+String(cfg.lat)+"&longitude="+String(cfg.lon)+"&current_weather=true";

  if(http.begin(client,url)){
    int code=http.GET();
    if(code==HTTP_CODE_OK){
      String p=http.getString();
      int i=p.indexOf("\"temperature\"");
      if(i>0){
        int c=p.indexOf(":",i);
        int e=p.indexOf(",",c);
        meteoTemp=p.substring(c+1,e).toFloat();
      }
    }
    http.end();
  }
}

// ================= DHT =====================
void updateDHT(){
  if(millis()-lastDHT<30000) return;
  lastDHT=millis();
  float t=dht.readTemperature();
  float h=dht.readHumidity();
  if(!isnan(t)) dhtTemp=t;
  if(!isnan(h)) dhtHum=h;
}

// ================= OTA =====================
void setupOTA(){
  ArduinoOTA.setHostname("CEAS-TPIC");
  ArduinoOTA.begin();
}

// ================= FILE =====================
void loadCfg(){
  if(LittleFS.exists(CFG_FILE)){
    File f=LittleFS.open(CFG_FILE,"r");
    f.read((uint8_t*)&cfg,sizeof(cfg));
    f.close();
  }
}
void saveCfg(){
  File f=LittleFS.open(CFG_FILE,"w");
  f.write((uint8_t*)&cfg,sizeof(cfg));
  f.close();
}

// ================= WEB API =====================
void handleConfig(){
  if(server.hasArg("time")) cfg.showTime=server.arg("time").toInt();
  if(server.hasArg("date")) cfg.showDate=server.arg("date").toInt();
  if(server.hasArg("weather")) cfg.showWeather=server.arg("weather").toInt();
  if(server.hasArg("dht")) cfg.showDHT=server.arg("dht").toInt();

  if(server.hasArg("tTime")) cfg.tTime=server.arg("tTime").toInt();
  if(server.hasArg("tDate")) cfg.tDate=server.arg("tDate").toInt();
  if(server.hasArg("tWeather")) cfg.tWeather=server.arg("tWeather").toInt();
  if(server.hasArg("tDHT")) cfg.tDHT=server.arg("tDHT").toInt();

  if(server.hasArg("day")) cfg.dayBrightness=server.arg("day").toInt();
  if(server.hasArg("night")) cfg.nightBrightness=server.arg("night").toInt();

  if(server.hasArg("lat")) cfg.lat=server.arg("lat").toFloat();
  if(server.hasArg("lon")) cfg.lon=server.arg("lon").toFloat();

  saveCfg();
  server.send(200,"text/plain","OK");
}

void handleStatus(){
  String s;
  s+="mode="+String(mode)+"\n";
  s+="wifi="+WiFi.localIP().toString()+"\n";
  s+="tempDHT="+String(dhtTemp)+"\n";
  s+="tempMeteo="+String(meteoTemp)+"\n";
  server.send(200,"text/plain",s);
}

// ================= IP DISPLAY =====================
bool ipShown=false;
void showIPOnceIfNeeded(){
  if(ipShown) return;
  ipShown=true;
  String ipStr="IP";
  IPAddress ip=WiFi.localIP();
  for(int i=0;i<4;i++){
    int n=ip[i];
    ipStr+=String(n/100);
    ipStr+=String((n/10)%10);
    ipStr+=String(n%10);
  }
  startScroll(ipStr);
}

// ================= SCHEDULER =====================
void setMode(DisplayMode m){ mode=m; modeTimer=millis(); }

void showTime(){
  time_t now=timeClient.getEpochTime();
  if(isDST(now)) now+=3600;
  struct tm *t=localtime(&now);
  uint8_t b[6]={t->tm_hour/10,t->tm_hour%10,t->tm_min/10,t->tm_min%10,t->tm_sec/10,t->tm_sec%10};
  startSlide(b);
}

void showDate(){
  time_t now=timeClient.getEpochTime();
  if(isDST(now)) now+=3600;
  struct tm *t=localtime(&now);
  uint8_t b[6]={t->tm_mday/10,t->tm_mday%10,(t->tm_mon+1)/10,(t->tm_mon+1)%10,(t->tm_year%100)/10,(t->tm_year%100)%10};
  startSlide(b);
}

void showWeather(){
  int t=(int)meteoTemp;
  uint8_t b[6]={0,0,t/10,t%10,0,0};
  startSlide(b);
}

void showDHT(){
  int t=(int)dhtTemp;
  uint8_t b[6]={0,0,t/10,t%10,0,0};
  startSlide(b);
}

void updateScheduler(){
  unsigned long elapsed=millis()-modeTimer;
  switch(mode){
    case MODE_TIME:
      if(elapsed>cfg.tTime*1000) setMode(cfg.showDate?MODE_DATE:MODE_WEATHER);
      break;
    case MODE_DATE:
      if(elapsed>cfg.tDate*1000) setMode(cfg.showWeather?MODE_WEATHER:MODE_DHT);
      break;
    case MODE_WEATHER:
      if(elapsed>cfg.tWeather*1000) setMode(cfg.showDHT?MODE_DHT:MODE_TIME);
      break;
    case MODE_DHT:
      if(elapsed>cfg.tDHT*1000) setMode(MODE_TIME);
      break;
  }
}

// ================= SETUP =====================
void setupAll(){
  Serial.begin(115200);
  LittleFS.begin();
  loadCfg();

  pinMode(PIN_SER,OUTPUT);
  pinMode(PIN_SRCLK,OUTPUT);
  pinMode(PIN_RCLK,OUTPUT);
  pinMode(PIN_OE,OUTPUT);
  analogWriteRange(255);

  dht.begin();

  WiFiManager wm;
  wm.autoConnect("CEAS-TPIC");

  timeClient.begin();
  setupOTA();

  server.on("/config",handleConfig);
  server.on("/status",handleStatus);
  server.begin();

  showIPOnceIfNeeded();
}

// ================= LOOP =====================
void loopAll(){
  ArduinoOTA.handle();
  timeClient.update();
  applyDimming();
  updateWeather();
  updateDHT();

  refreshDisplay();
  updateSlide();
  updateScroll();

  updateScheduler();

  if(!animating && !scrolling){
    switch(mode){
      case MODE_TIME: showTime(); break;
      case MODE_DATE: showDate(); break;
      case MODE_WEATHER: showWeather(); break;
      case MODE_DHT: showDHT(); break;
    }
  }

  server.handleClient();
}

// ================= ARDUINO =====================
void setup(){ setupAll(); }
void loop(){ loopAll(); }
