// ESP32-CAM AI Thinker -> AWS IoT Core (MQTT sobre TLS mutuo)
// Publica un JPEG QVGA completo por mensaje en semaforo/semaforo01/foto.
//
// Arduino IDE 1.8.19 | esp32 (Espressif) 3.3.11 | Placa: AI Thinker ESP32-CAM
// PSRAM: Enabled | Partition: Huge APP (3MB No OTA/1MB SPIFFS)
// Libreria necesaria: PubSubClient (Nick O'Leary)

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include "esp_camera.h"

#include "board_config.h"  // CAMERA_MODEL_AI_THINKER
#include "secrets.h"       // WiFi + endpoint + certificados (no se sube a Git)

// ===========================
// Configuracion
// ===========================
// AWS_ENDPOINT y AWS_PORT se definen en secrets.h (ver secrets.h.example)
static const char *CLIENT_ID = "semaforo01-cam";  // exacto, lo exige la politica
static const char *TOPIC_FOTO = "semaforo/semaforo01/foto";

// Intervalo entre fotos (minimo permitido: 5000 ms)
#define INTERVALO_MS 10000UL

#define CALIDAD_JPEG 12             // numero mas alto = mas compresion
#define MAX_BYTES_CAMARA 60000UL    // si lo supera, se recaptura mas comprimido
#define MAX_BYTES_LAMBDA 102400UL   // la Lambda descarta lo que pase de esto
#define MAX_RECAPTURAS 3
#define BLOQUE_BYTES 1024

#define TIMEOUT_WIFI_MS 20000UL
#define REINTENTO_MQTT_MS 5000UL
#define REINICIO_SIN_ENVIO_MS 300000UL  // 5 min sin enviar nada -> reiniciar

// ===========================
// Estado
// ===========================
WiFiClientSecure clienteTLS;
PubSubClient mqtt(clienteTLS);

unsigned long tUltimaFoto = 0;
unsigned long tUltimoIntentoMqtt = 0;
unsigned long tUltimoEnvioOk = 0;
bool horaSincronizada = false;

// ===========================
// Camara
// ===========================
bool iniciarCamara() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;

  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;

  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;

  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;

  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;

  config.xclk_freq_hz = 20000000;
  config.frame_size = FRAMESIZE_QVGA;  // 320x240
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST;  // evitar cuadros viejos
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.jpeg_quality = CALIDAD_JPEG;
  config.fb_count = 2;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("[CAM] Fallo al iniciar: 0x%x\n", err);
    return false;
  }

  sensor_t *s = esp_camera_sensor_get();
  if (s == NULL) {
    Serial.println("[CAM] Sensor no encontrado");
    return false;
  }
  s->set_framesize(s, FRAMESIZE_QVGA);

  Serial.println("[CAM] Inicializada (QVGA, JPEG)");
  return true;
}

// Captura un JPEG valido de <= MAX_BYTES_CAMARA. Devuelve NULL si no se pudo.
// El que llama debe devolver el buffer con esp_camera_fb_return().
camera_fb_t *capturarFoto() {
  sensor_t *s = esp_camera_sensor_get();
  int calidad = CALIDAD_JPEG;
  camera_fb_t *fb = NULL;

  for (int intento = 0; intento <= MAX_RECAPTURAS; intento++) {
    // Descartar un cuadro por si quedo uno viejo en cola (o con otra calidad)
    camera_fb_t *viejo = esp_camera_fb_get();
    if (viejo) esp_camera_fb_return(viejo);

    fb = esp_camera_fb_get();
    if (!fb) {
      Serial.println("[CAM] Captura fallida");
      break;
    }

    if (fb->len <= MAX_BYTES_CAMARA) {
      break;  // tamano aceptable
    }

    Serial.printf("[CAM] Foto de %u B supera %lu B (calidad %d)\n", (unsigned)fb->len, MAX_BYTES_CAMARA, calidad);
    esp_camera_fb_return(fb);
    fb = NULL;

    if (intento == MAX_RECAPTURAS) {
      Serial.println("[CAM] Se descarta: sigue demasiado grande");
      break;
    }
    calidad = min(calidad + 4, 63);
    s->set_quality(s, calidad);
  }

  s->set_quality(s, CALIDAD_JPEG);  // restaurar para la siguiente foto

  if (fb) {
    bool esJpeg = fb->len >= 2 && fb->buf[0] == 0xFF && fb->buf[1] == 0xD8;
    if (!esJpeg || fb->len > MAX_BYTES_LAMBDA) {
      Serial.println("[CAM] Frame invalido (no JPEG o demasiado grande)");
      esp_camera_fb_return(fb);
      return NULL;
    }
  }
  return fb;
}

// ===========================
// Red
// ===========================
bool conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;

  Serial.printf("[WIFI] Conectando a %s", WIFI_SSID);
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < TIMEOUT_WIFI_MS) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WIFI] Conectado, IP %s\n", WiFi.localIP().toString().c_str());
    return true;
  }
  Serial.println("[WIFI] No se pudo conectar");
  return false;
}

// TLS valida fechas de certificados: la hora debe estar en hora antes de conectar
bool sincronizarHora() {
  if (horaSincronizada) return true;

  Serial.print("[NTP] Sincronizando hora");
  configTime(0, 0, "pool.ntp.org", "time.google.com", "time.cloudflare.com");

  unsigned long t0 = millis();
  while (time(nullptr) < 1700000000UL && millis() - t0 < 15000UL) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (time(nullptr) >= 1700000000UL) {
    horaSincronizada = true;
    Serial.printf("[NTP] Hora UTC: %lu\n", (unsigned long)time(nullptr));
    return true;
  }
  Serial.println("[NTP] No se pudo sincronizar");
  return false;
}

// Sin usuario/clave, sin Last Will, sin suscripciones (la politica solo permite Connect y Publish)
bool conectarMQTT() {
  if (mqtt.connected()) return true;
  if (!conectarWiFi() || !sincronizarHora()) return false;

  Serial.printf("[MQTT] Conectando a %s como %s...\n", AWS_ENDPOINT, CLIENT_ID);
  if (mqtt.connect(CLIENT_ID)) {
    Serial.println("[MQTT] Conectado");
    return true;
  }
  Serial.printf("[MQTT] Fallo, state=%d\n", mqtt.state());
  return false;
}

// Un mensaje MQTT = una foto completa, bytes del JPEG tal cual (QoS 0, sin retain)
bool publicarFoto(camera_fb_t *fb) {
  bool ok = mqtt.beginPublish(TOPIC_FOTO, fb->len, false);
  size_t enviado = 0;

  while (ok && enviado < fb->len) {
    size_t bloque = min((size_t)BLOQUE_BYTES, fb->len - enviado);
    size_t n = mqtt.write(fb->buf + enviado, bloque);
    if (n == 0) ok = false;
    enviado += n;
  }

  if (ok) {
    ok = mqtt.endPublish();
  } else {
    mqtt.disconnect();  // un mensaje a medias deja la conexion inservible
  }
  return ok;
}

void tomarYEnviarFoto() {
  camera_fb_t *fb = capturarFoto();
  if (!fb) return;

  size_t len = fb->len;
  bool ok = publicarFoto(fb);
  esp_camera_fb_return(fb);  // devolver siempre el buffer

  if (ok) {
    tUltimoEnvioOk = millis();
    Serial.printf("[ENVIO] OK, %u bytes\n", (unsigned)len);
  } else {
    Serial.printf("[ENVIO] FALLO, %u bytes, mqtt.state=%d\n", (unsigned)len, mqtt.state());
  }
}

// ===========================
// Arduino
// ===========================
void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  Serial.println();
  Serial.println("=== ESP32-CAM -> AWS IoT Core ===");

  if (!psramFound()) {
    Serial.println("[ERROR] PSRAM no detectada. Activar PSRAM en el menu de la placa.");
  }

  if (!iniciarCamara()) {
    Serial.println("[ERROR] Camara no disponible. Reiniciando en 5 s...");
    delay(5000);
    ESP.restart();
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);

  clienteTLS.setCACert(AWS_ROOT_CA);
  clienteTLS.setCertificate(AWS_CERTIFICADO);
  clienteTLS.setPrivateKey(AWS_LLAVE);
  clienteTLS.setHandshakeTimeout(30);  // segundos

  mqtt.setServer(AWS_ENDPOINT, AWS_PORT);
  mqtt.setKeepAlive(60);
  mqtt.setSocketTimeout(15);
  // No se necesita setBufferSize: la foto se envia por partes con beginPublish/write

  tUltimoEnvioOk = millis();
  tUltimaFoto = millis() - INTERVALO_MS;  // primera foto en cuanto haya conexion
}

void loop() {
  mqtt.loop();

  if (!mqtt.connected()) {
    if (millis() - tUltimoIntentoMqtt >= REINTENTO_MQTT_MS) {
      tUltimoIntentoMqtt = millis();
      conectarMQTT();
    }
  } else {
    unsigned long intervalo = max((unsigned long)INTERVALO_MS, 5000UL);
    if (millis() - tUltimaFoto >= intervalo) {
      tUltimaFoto = millis();
      tomarYEnviarFoto();
    }
  }

  // Perro guardian: si lleva mucho sin enviar nada, reiniciar
  if (millis() - tUltimoEnvioOk > REINICIO_SIN_ENVIO_MS) {
    Serial.println("[WDT] Sin envios en 5 min, reiniciando...");
    delay(200);
    ESP.restart();
  }

  delay(10);
}
