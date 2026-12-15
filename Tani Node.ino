// GreenGuard - ESP32 + DHT22 + soil + leaf wetness + relay pompa/kipas + Telegram
// Library (Library Manager): "DHT sensor library" (Adafruit), "Adafruit Unified Sensor",
// "UniversalTelegramBot" (Brian Lough), "ArduinoJson" v6/v7

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <ArduinoJson.h>
#include <DHT.h>

// ================== ISI DATA KAMU ==================
#define WIFI_SSID "isi_nama_wifi"
#define WIFI_PASS "isi_password_wifi"
#define BOT_TOKEN "isi_token_bot"
#define CHAT_ID   "isi_chat_id"

// ================== PIN (SESUAIKAN DENGAN KABELMU) ==================
const int PIN_DHT_DATA  = 4;    // kabel data DHT22
const int PIN_DHT_VCC   = 17;   // dari kodemu: GPIO17 = (+) DHT22
const int PIN_DHT_GND   = 15;   // dari kodemu: GPIO15 = (-) DHT22
const int PIN_SOIL      = 34;   // ADC1 (analog tanah)
const int PIN_LEAF      = 35;   // ADC1 (analog daun)
const int PIN_RELAY_PUMP = 26;  // relay 1 -> pompa
const int PIN_RELAY_FAN  = 27;  // relay 2 -> kipas

// Kebanyakan modul relay 1-channel/2-channel aktif LOW (IN = LOW -> relay nyala)
// Kalau relay malah terbalik, ubah jadi false
const bool RELAY_ACTIVE_LOW = true;

// ================== KALIBRASI & AMBANG ==================
const int SOIL_DRY_RAW = 3200;  // nilai ADC saat sensor di udara (kering)
const int SOIL_WET_RAW = 1400;  // nilai ADC saat sensor dicelup air
const int LEAF_WET_RAW = 2000;  // di bawah nilai ini dianggap daun basah (kalibrasi sendiri)

const float SUHU_KIPAS_ON   = 30.0;  // kipas nyala jika suhu >= ini
const float SUHU_KIPAS_OFF  = 28.0;
const float HUM_KIPAS_ON    = 85.0;  // ATAU kelembaban udara >= ini
const float HUM_KIPAS_OFF   = 80.0;

const int  TANAH_POMPA_ON   = 40;    // pompa nyala jika tanah < 40%
const int  TANAH_POMPA_OFF  = 60;    // pompa mati jika tanah >= 60%
const int  TANAH_KRITIS     = 25;    // di bawah ini tetap siram walau daun basah
const unsigned long POMPA_MAX_MS   = 20000;   // batas aman satu siraman
const unsigned long POMPA_JEDA_MS  = 60000;   // jeda minimal antar siraman

// ================== OBJEK & STATE ==================
#define DHTTYPE DHT22
DHT dht(PIN_DHT_DATA, DHTTYPE);
WiFiClientSecure secured_client;
UniversalTelegramBot bot(BOT_TOKEN, secured_client);

bool autoMode = true;            // default NYALA supaya otomatis langsung jalan
bool pompaOn = false, kipasOn = false;
float suhu = NAN, hum = NAN;
int tanahPct = 0, leafRaw = 4095;
unsigned long pompaStart = 0, pompaStop = 0;
unsigned long tSensor = 0, tBot = 0, tWifi = 0;

// ================== RELAY ==================
void setRelay(int pin, bool on) {
  digitalWrite(pin, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
}
void setPompa(bool on) {
  if (on == pompaOn) return;
  pompaOn = on;
  setRelay(PIN_RELAY_PUMP, on);
  if (on) pompaStart = millis(); else pompaStop = millis();
  Serial.println(on ? "POMPA ON" : "POMPA OFF");
}
void setKipas(bool on) {
  if (on == kipasOn) return;
  kipasOn = on;
  setRelay(PIN_RELAY_FAN, on);
  Serial.println(on ? "KIPAS ON" : "KIPAS OFF");
}

// ================== SENSOR ==================
int bacaRataRata(int pin) {
  long s = 0;
  for (int i = 0; i < 10; i++) { s += analogRead(pin); delay(2); }
  return s / 10;
}
void bacaSensor() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t) && !isnan(h)) { suhu = t; hum = h; }
  else Serial.println("DHT22 gagal terbaca (cek kabel/pin data)");

  int soilRaw = bacaRataRata(PIN_SOIL);
  tanahPct = constrain(map(soilRaw, SOIL_DRY_RAW, SOIL_WET_RAW, 0, 100), 0, 100);
  leafRaw = bacaRataRata(PIN_LEAF);

  Serial.printf("Suhu:%.1f C  Hum:%.1f %%  TanahRaw:%d (%d%%)  DaunRaw:%d  Pompa:%d Kipas:%d Auto:%d\n",
                suhu, hum, soilRaw, tanahPct, leafRaw, pompaOn, kipasOn, autoMode);
}

// ================== LOGIKA OTOMATIS ==================
void otomatis() {
  if (!autoMode) return;

  // ---- Kipas: suhu ATAU kelembaban udara (hysteresis) ----
  if (!isnan(suhu) && !isnan(hum)) {
    if (!kipasOn && (suhu >= SUHU_KIPAS_ON || hum >= HUM_KIPAS_ON)) setKipas(true);
    else if (kipasOn && suhu <= SUHU_KIPAS_OFF && hum <= HUM_KIPAS_OFF) setKipas(false);
  }

  // ---- Pompa ----
  bool daunBasah = leafRaw < LEAF_WET_RAW;
  unsigned long now = millis();

  if (pompaOn) {
    if (tanahPct >= TANAH_POMPA_OFF || now - pompaStart >= POMPA_MAX_MS) setPompa(false);
  } else {
    bool jedaCukup = (pompaStop == 0) || (now - pompaStop >= POMPA_JEDA_MS);
    bool perluSiram = tanahPct < TANAH_POMPA_ON;
    // hindari menyiram saat daun basah (risiko jamur), kecuali tanah kritis
    bool bolehSiram = !daunBasah || tanahPct < TANAH_KRITIS;
    if (perluSiram && jedaCukup && bolehSiram) setPompa(true);
  }
}

// ================== TELEGRAM ==================
String statusText() {
  String s = "Status GreenGuard\n";
  s += "Suhu: " + (isnan(suhu) ? String("gagal baca") : String(suhu, 1) + " C") + "\n";
  s += "Kelembaban udara: " + (isnan(hum) ? String("gagal baca") : String(hum, 1) + " %") + "\n";
  s += "Kelembaban tanah: " + String(tanahPct) + " %\n";
  s += String("Daun: ") + (leafRaw < LEAF_WET_RAW ? "basah" : "kering") + "\n";
  s += String("Pompa: ") + (pompaOn ? "ON" : "OFF") + "\n";
  s += String("Kipas: ") + (kipasOn ? "ON" : "OFF") + "\n";
  s += String("Mode otomatis: ") + (autoMode ? "ON" : "OFF");
  return s;
}

void tanganiPesan(int jumlah) {
  for (int i = 0; i < jumlah; i++) {
    String chat = String(bot.messages[i].chat_id);
    String cmd = bot.messages[i].text;
    if (chat != String(CHAT_ID)) { bot.sendMessage(chat, "Tidak diizinkan.", ""); continue; }

    if (cmd == "/start" || cmd == "/help") {
      bot.sendMessage(chat,
        "Perintah:\n/status\n/kipas_on /kipas_off\n/pompa_on /pompa_off\n/auto_on /auto_off", "");
    } else if (cmd == "/status") {
      bacaSensor();
      bot.sendMessage(chat, statusText(), "");
    } else if (cmd == "/kipas_on")  { autoMode = false; setKipas(true);  bot.sendMessage(chat, "Kipas ON (mode otomatis dimatikan)", ""); }
    else if (cmd == "/kipas_off")   { autoMode = false; setKipas(false); bot.sendMessage(chat, "Kipas OFF (mode otomatis dimatikan)", ""); }
    else if (cmd == "/pompa_on")    { autoMode = false; setPompa(true);  bot.sendMessage(chat, "Pompa ON (mode otomatis dimatikan)", ""); }
    else if (cmd == "/pompa_off")   { autoMode = false; setPompa(false); bot.sendMessage(chat, "Pompa OFF (mode otomatis dimatikan)", ""); }
    else if (cmd == "/auto_on")     { autoMode = true;  bot.sendMessage(chat, "Mode otomatis ON", ""); }
    else if (cmd == "/auto_off")    { autoMode = false; bot.sendMessage(chat, "Mode otomatis OFF", ""); }
    else bot.sendMessage(chat, "Perintah tidak dikenal. Kirim /help", "");
  }
}

// ================== WIFI ==================
void sambungWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("Menyambung WiFi");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) { delay(500); Serial.print("."); }
  Serial.println(WiFi.status() == WL_CONNECTED ? "\nTERSAMBUNG: " + WiFi.localIP().toString() : "\nWiFi gagal (otomatis tetap jalan)");
}

// ================== SETUP & LOOP ==================
void setup() {
  Serial.begin(115200);
  delay(500);

  // Matikan relay dulu sebelum pin dijadikan output (cegah nyala sesaat)
  digitalWrite(PIN_RELAY_PUMP, RELAY_ACTIVE_LOW ? HIGH : LOW);
  digitalWrite(PIN_RELAY_FAN,  RELAY_ACTIVE_LOW ? HIGH : LOW);
  pinMode(PIN_RELAY_PUMP, OUTPUT);
  pinMode(PIN_RELAY_FAN, OUTPUT);
  setRelay(PIN_RELAY_PUMP, false);
  setRelay(PIN_RELAY_FAN, false);

  // Daya DHT22 dari GPIO (sesuai kode lama). Lebih aman: sambung ke 3V3 & GND langsung.
  pinMode(PIN_DHT_VCC, OUTPUT); digitalWrite(PIN_DHT_VCC, HIGH);
  pinMode(PIN_DHT_GND, OUTPUT); digitalWrite(PIN_DHT_GND, LOW);
  delay(1500);
  dht.begin();

  analogReadResolution(12);
  secured_client.setInsecure();   // tanpa verifikasi sertifikat (mudah, kurang aman)

  sambungWifi();
  bacaSensor();

  // Tes relay saat boot: kipas lalu pompa menyala 1 detik
  Serial.println("Tes relay...");
  setKipas(true);  delay(1000); setKipas(false);
  setPompa(true);  delay(1000); setPompa(false);
  pompaStop = 0;

  if (WiFi.status() == WL_CONNECTED) bot.sendMessage(CHAT_ID, "GreenGuard aktif. Kirim /help", "");
}

void loop() {
  unsigned long now = millis();

  if (now - tSensor >= 2000) {          // baca sensor + logika tiap 2 detik
    tSensor = now;
    bacaSensor();
    otomatis();
  }

  if (WiFi.status() != WL_CONNECTED) {
    if (now - tWifi >= 30000) { tWifi = now; sambungWifi(); }
  } else if (now - tBot >= 2000) {      // cek Telegram tiap 2 detik
    tBot = now;
    int n = bot.getUpdates(bot.last_message_received + 1);
    while (n) { tanganiPesan(n); n = bot.getUpdates(bot.last_message_received + 1); }
  }
}