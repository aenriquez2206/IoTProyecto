// ============================================================
// ESP32 CONTROLADOR - Semaforo IoT para personas ciegas
//   Sensores : HC-SR04, PIR, FC-37 (lluvia)
//   Actuadores: Buzzer (con prioridad), Servomotor (vibracion)
//   Nube     : AWS IoT Core (MQTT/TLS, puerto 8883)
//     publica     -> semaforo/semaforo01/sensores
//     suscrito a  -> semaforo/semaforo01/resultado  {"luz","confianza","ts"}
// Requiere: esp32 by Espressif 3.x, libreria PubSubClient
//
// VERSION CORREGIDA (sin compilar ni probar en la placa)
//   Sonidos : agudo y rapido = CRUCE | grave y lento = ESPERE
//             muy grave y largo = sin informacion
//   Jerarquia: semaforo > peaton PIR > lluvia
//   Errores : resultados viejos, atrasados o sin ts; sin conexion; lluvia
//             repetitiva; avisos perdidos; tono pegado; rafagas de envios;
//             nombre del campo movimiento_detectado
// ============================================================

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include "secrets.h"   // WiFi, endpoint y certificados (copiar secrets.h.example)

// Tipos definidos ANTES de cualquier funcion (el IDE de Arduino genera prototipos
// automaticamente y necesita conocerlos).
struct Paso { uint16_t freq; uint16_t ms; };   // freq 0 = silencio
enum Luz { LUZ_DESCONOCIDA, LUZ_ROJO, LUZ_AMARILLO, LUZ_VERDE };

// ==========================================
// PINES
// ==========================================
// Sensores: se mantienen los pines del prototipo probado (TRIG/ECHO con TXS0108E).
// Si cableas segun el diagrama final (TRIG 26, ECHO 25, PIR 27), cambia SOLO estas lineas.
const int TRIG       = 5;
const int ECHO       = 18;
const int PIR_PIN    = 26;
const int SENSOR_A0  = 34;   // ADC1: funciona con WiFi activo
const int SENSOR_D0  = 27;
const int SERVO_PIN  = 13;
const int BUZZER_PIN = 23;

// Canales LEDC separados (0 y 2 -> timers distintos) para que el tono
// del buzzer no altere los 50 Hz del servo.
const int SERVO_CANAL  = 0;
const int BUZZER_CANAL = 2;

// ==========================================
// IDENTIDAD Y TOPICS (deben coincidir con Terraform)
// ==========================================
const char* DEVICE_ID    = "semaforo01";
const char* MQTT_CLIENT  = "semaforo01-ctrl";   // = nombre del thing
const char* TOPIC_PUB    = "semaforo/semaforo01/sensores";
const char* TOPIC_SUB    = "semaforo/semaforo01/resultado";

// ==========================================
// REGLAS DEL PROYECTO (valores provisionales segun el documento)
// ==========================================
// Distancia (cm)
const float DIST_MAX_SALIDA   = 60.0;   // OE2: objetos hasta 60 cm
const float UMBRAL_MUY_CERCA  = 20.0;
const float UMBRAL_CERCA      = 40.0;

// Lluvia (% de humedad: 0 = seco, 100 = mojado)
const int PCT_LLOVIZNA = 10;
const int PCT_MODERADA = 40;
const int PCT_FUERTE   = 70;
const int PCT_SECO     = 7;    // histeresis: deja de llover por debajo de este valor

// Telemetria
const unsigned long INTERVALO_REPOSO    = 10000;  // sin presencia
const unsigned long INTERVALO_PRESENCIA = 2000;   // con presencia
const unsigned long INTERVALO_MINIMO     = 1000;   // tope tambien para cambios de estado

// Resultado de la camara
const float         CONFIANZA_MIN     = 0.7;
const unsigned long VIGENCIA_LUZ_MS   = 15000;    // pasado este tiempo, se ignora
const long          VIGENCIA_TS_S     = 8;        // antiguedad maxima aceptada al recibir

// ==========================================
// TELEMETRIA
// ==========================================
struct Telemetria {
  float distancia_cm = -1;
  bool  distanciaValida = false;
  bool  objetoDetectado = false;

  bool  movimiento = false;
  bool  pirCalibrado = false;
  unsigned long detecciones = 0;
  float tiempoActivo = 0;

  int   lluviaAnalogico = 0;
  int   lluviaDigital = 0;
  int   lluviaPct = 0;
  bool  lluviaDetectada = false;
  bool  lluviaValida = false;
};
Telemetria datos;

const char* estadoDistancia = "DESPEJADO";
const char* estadoLluvia    = "SECO";

// Para detectar cambios
const char* prevEstadoDistancia = "DESPEJADO";
const char* prevEstadoLluvia    = "SECO";
bool prevObjeto = false;
bool prevMovimiento = false;
bool prevLluviaDet = false;

// ==========================================
// HC-SR04
// ==========================================
const int NUM_LECTURAS = 5;
const float DISTANCIA_MIN = 2.0;
const float DISTANCIA_MAX = 300.0;
float lecturas[NUM_LECTURAS];
int indiceLectura = 0;
int cantidadValidas = 0;
unsigned long ultimaLecturaUltrasonico = 0;
const unsigned long INTERVALO_ULTRASONICO = 60;

// ==========================================
// PIR
// ==========================================
bool previousState = false;
bool completePulse = false;
unsigned long highStart = 0, lowStart = 0, lastReport = 0, inicioCalibracion = 0;
const unsigned long TIEMPO_CALIBRACION = 60000;
// ==========================================
// LLUVIA
// ==========================================
unsigned long ultimaLecturaLluvia = 0;
const unsigned long INTERVALO_LLUVIA = 500;

// ==========================================
// RESULTADO DE LA CAMARA (semaforo)
// ==========================================
Luz luzActual = LUZ_DESCONOCIDA;
unsigned long luzRecibidaMs = 0;
bool luzNueva = false;

const char* nombreLuz(Luz l) {
  switch (l) {
    case LUZ_ROJO: return "ROJO";
    case LUZ_AMARILLO: return "AMARILLO";
    case LUZ_VERDE: return "VERDE";
    default: return "DESCONOCIDO";
  }
}

// ==========================================
// RED
// ==========================================
WiFiClientSecure net;
PubSubClient mqttClient(net);
unsigned long ultimoIntentoWiFi = 0, ultimoIntentoMQTT = 0;
const unsigned long REINTENTO_MS = 5000;

// ==========================================
// PUBLICACION
// ==========================================
unsigned long ultimaPublicacion = 0;
bool publicacionPendiente = false;
const char* motivoPublicacion = "Publicacion periodica";

// ============================================================
// BUZZER CON PRIORIDAD  (3 = semaforo > 2 = peaton PIR > 1 = lluvia)
//   Agudo y rapido = CRUCE    |    Grave y lento = ESPERE
// ============================================================
// Requiere buzzer PASIVO. Ajustar aqui los tonos si no se distinguen en la calle.
const uint16_t TONO_GRAVE = 700, TONO_MEDIO = 1500, TONO_AGUDO = 2500;
const uint16_t TONO_MUY_GRAVE = 500;

const Paso P_CRUCE[]    = {{TONO_AGUDO,70},{0,70},{TONO_AGUDO,70},{0,70},{TONO_AGUDO,70},
                           {0,70},{TONO_AGUDO,70},{0,70},{TONO_AGUDO,70},{0,70}};     // verde: tictac agudo
const Paso P_ESPERE[]   = {{TONO_GRAVE,250}};                                        // rojo y ambar: un golpe grave
const Paso P_SIN_INFO[] = {{TONO_MUY_GRAVE,1200}};                                   // tono muy grave y largo
const Paso P_PIR[]      = {{TONO_MEDIO,60},{0,60},{TONO_MEDIO,60}};                  // doble toque medio
const Paso P_LLUVIA[]   = {{TONO_GRAVE,150},{TONO_AGUDO,150},{TONO_GRAVE,150},{TONO_AGUDO,150}}; // sirena
#define NPASOS(p) (sizeof(p) / sizeof((p)[0]))

const uint8_t PRIO_LLUVIA = 1, PRIO_PIR = 2, PRIO_LUZ = 3;

const Paso* bzPasos = nullptr;
uint8_t bzN = 0, bzIdx = 0, bzPrio = 0;
bool bzActivo = false;
unsigned long bzFin = 0;

void bzAplicarPaso() {
  ledcWriteTone(BUZZER_PIN, bzPasos[bzIdx].freq);
  bzFin = millis() + bzPasos[bzIdx].ms;
}

bool pirPendiente = false;            // OE3: hay que avisar de peaton cercano
unsigned long pirPendienteDesde = 0;
bool lluviaAvisada = false;           // la lluvia se avisa una vez, al empezar

// Devuelve true si el patron se acepto. Una alerta no interrumpe a otra
// de igual o mayor prioridad.
bool solicitarAlerta(const Paso* pasos, uint8_t n, uint8_t prio) {
  if (bzActivo && prio <= bzPrio) return false;
  // El aviso interrumpido se vuelve a pedir cuando el buzzer quede libre
  if (bzActivo && bzPrio == PRIO_PIR) { pirPendiente = true; pirPendienteDesde = millis(); }
  if (bzActivo && bzPrio == PRIO_LLUVIA) lluviaAvisada = false;
  bzPasos = pasos; bzN = n; bzPrio = prio; bzIdx = 0; bzActivo = true;
  bzAplicarPaso();
  return true;
}

void silenciarBuzzer() {
  ledcWriteTone(BUZZER_PIN, 0);
  bzActivo = false;
}

void actualizarBuzzer() {
  if (!bzActivo || millis() < bzFin) return;
  bzIdx++;
  if (bzIdx >= bzN) {
    ledcWriteTone(BUZZER_PIN, 0);
    bzActivo = false;
  } else {
    bzAplicarPaso();
  }
}

// ============================================================
// SERVO (vibracion cuando hay objeto a <= 60 cm; mas rapido si esta mas cerca)
// ============================================================
unsigned long servoUltimo = 0;
bool servoLado = false;

void servoAngulo(int ang) {
  uint32_t us = 500 + (ang * 1900UL) / 180;          // 500..2400 us
  ledcWrite(SERVO_PIN, (us * 65535UL) / 20000UL);    // 50 Hz, 16 bits
}

void actualizarServo() {
  if (!datos.objetoDetectado) {
    if (servoUltimo != 0) { servoAngulo(90); servoUltimo = 0; }
    return;
  }
  float d = constrain(datos.distancia_cm, 20.0, DIST_MAX_SALIDA);
  unsigned long periodo = 60 + (unsigned long)((d - 20.0) * 240.0 / (DIST_MAX_SALIDA - 20.0)); // 60..300 ms
  unsigned long now = millis();
  if (now - servoUltimo >= periodo) {
    servoUltimo = now ? now : 1;
    servoLado = !servoLado;
    servoAngulo(servoLado ? 70 : 110);
  }
}

// ============================================================
// HC-SR04
// ============================================================
float medirDistancia() {
  digitalWrite(TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG, LOW);
  unsigned long duracion = pulseIn(ECHO, HIGH, 20000);
  if (duracion == 0) return -1;
  float d = duracion * 0.0343 / 2;
  if (d < DISTANCIA_MIN || d > DISTANCIA_MAX) return -1;
  return d;
}

void procesarUltrasonico() {
  unsigned long now = millis();
  if (now - ultimaLecturaUltrasonico < INTERVALO_ULTRASONICO) return;
  ultimaLecturaUltrasonico = now;

  float d = medirDistancia();
  if (d != -1) lecturas[cantidadValidas++] = d;
  indiceLectura++;

  if (indiceLectura >= NUM_LECTURAS) {
    if (cantidadValidas >= 3) {
      for (int i = 0; i < cantidadValidas - 1; i++)
        for (int j = i + 1; j < cantidadValidas; j++)
          if (lecturas[i] > lecturas[j]) { float t = lecturas[i]; lecturas[i] = lecturas[j]; lecturas[j] = t; }

      float mediana = (cantidadValidas % 2 == 0)
        ? (lecturas[cantidadValidas / 2 - 1] + lecturas[cantidadValidas / 2]) / 2.0
        : lecturas[cantidadValidas / 2];

      datos.distancia_cm = mediana;
      datos.distanciaValida = true;
    } else {
      datos.distancia_cm = -1;          // sin eco: nada dentro del rango
      datos.distanciaValida = false;
    }
    // OE2: la salida se limita a 60 cm
    datos.objetoDetectado = datos.distanciaValida && datos.distancia_cm <= DIST_MAX_SALIDA;
    indiceLectura = 0;
    cantidadValidas = 0;
  }
}

void clasificarDistancia() {
  if (!datos.objetoDetectado)               estadoDistancia = "DESPEJADO";
  else if (datos.distancia_cm < UMBRAL_MUY_CERCA) estadoDistancia = "MUY_CERCA";
  else if (datos.distancia_cm < UMBRAL_CERCA)     estadoDistancia = "CERCA";
  else                                            estadoDistancia = "DESPEJADO";
}

// ============================================================
// LLUVIA
// ============================================================
void procesarLluvia() {
  unsigned long now = millis();
  if (now - ultimaLecturaLluvia < INTERVALO_LLUVIA) return;
  ultimaLecturaLluvia = now;

  long suma = 0;
  for (int i = 0; i < 8; i++) suma += analogRead(SENSOR_A0);
  datos.lluviaAnalogico = suma / 8;
  datos.lluviaDigital = digitalRead(SENSOR_D0);
  // FC-37: valor alto = seco (~4095), bajo = mojado
  datos.lluviaPct = constrain((4095 - datos.lluviaAnalogico) * 100L / 4095, 0, 100);
  datos.lluviaDetectada = datos.lluviaPct >= (datos.lluviaDetectada ? PCT_SECO : PCT_LLOVIZNA);
  datos.lluviaValida = true;
}

void clasificarLluvia() {
  if      (datos.lluviaPct >= PCT_FUERTE)   estadoLluvia = "FUERTE";
  else if (datos.lluviaPct >= PCT_MODERADA) estadoLluvia = "MODERADA";
  else if (datos.lluviaPct >= PCT_LLOVIZNA) estadoLluvia = "LLOVIZNA";
  else                                      estadoLluvia = "SECO";
}

// ============================================================
// PIR
// ============================================================
void procesarPIR() {
  unsigned long now = millis();

  if (!datos.pirCalibrado) {
    if (now - inicioCalibracion >= TIEMPO_CALIBRACION) {
      previousState = digitalRead(PIR_PIN);
      highStart = lowStart = now;
      datos.pirCalibrado = true;
      datos.movimiento = previousState;
      publicacionPendiente = true;
      motivoPublicacion = "PIR calibrado";
      Serial.println("[PIR] Sensor listo");
    }
    return;
  }

  bool currentState = digitalRead(PIR_PIN);

  if (currentState != previousState) {
    datos.movimiento = currentState;
    if (currentState == HIGH) {
      datos.detecciones++;
      highStart = now;
      completePulse = true;
      pirPendiente = true;                 // pedir alerta de peaton cercano
      pirPendienteDesde = now;
      Serial.print("[PIR] MOVIMIENTO DETECTADO #");
      Serial.println(datos.detecciones);
    } else {
      Serial.println("[PIR] FIN DE ACTIVACION");
      lowStart = now;
      completePulse = false;
    }
    previousState = currentState;
  }

  datos.tiempoActivo = (currentState == HIGH) ? (now - highStart) / 1000.0 : 0;
}

// ============================================================
// CAMBIOS DE ESTADO (publicacion inmediata)
// ============================================================
void detectarCambios() {
  bool cambio = false;
  if (strcmp(estadoDistancia, prevEstadoDistancia) != 0) { Serial.print("[ESTADO] Distancia: "); Serial.println(estadoDistancia); prevEstadoDistancia = estadoDistancia; cambio = true; }
  if (strcmp(estadoLluvia, prevEstadoLluvia) != 0)       { Serial.print("[ESTADO] Lluvia: ");    Serial.println(estadoLluvia);    prevEstadoLluvia = estadoLluvia;       cambio = true; }
  if (datos.objetoDetectado != prevObjeto)               { prevObjeto = datos.objetoDetectado;       cambio = true; }
  if (datos.movimiento != prevMovimiento)                { prevMovimiento = datos.movimiento;        cambio = true; }
  if (datos.lluviaDetectada != prevLluviaDet)            { prevLluviaDet = datos.lluviaDetectada;    cambio = true; }
  if (cambio) { publicacionPendiente = true; motivoPublicacion = "Cambio de estado"; }
}

// ============================================================
// ALERTAS SONORAS (OE1, OE3, OE4)
// ============================================================
unsigned long ultAlertaLuz = 0;
Luz luzAnunciada = LUZ_DESCONOCIDA;
const unsigned long REPETIR_CRUCE_MS  = 700;     // continuo
const unsigned long REPETIR_ESPERE_MS = 1500;    // lento
const unsigned long EXPIRA_PIR_MS     = 3000;

bool luzVigente() {
  return mqttClient.connected() && luzActual != LUZ_DESCONOCIDA
         && (millis() - luzRecibidaMs) <= VIGENCIA_LUZ_MS;
}

void gestionarAlertas() {
  unsigned long now = millis();
  bool vigente = luzVigente();

  // 1) Semaforo (maxima prioridad)
  if (vigente) {
    bool cambio = luzActual != luzAnunciada;
    // Un color nuevo corta al instante el sonido del color anterior
    if (cambio && bzActivo && bzPrio == PRIO_LUZ) silenciarBuzzer();
    unsigned long cada = (luzActual == LUZ_VERDE) ? REPETIR_CRUCE_MS : REPETIR_ESPERE_MS;
    if (cambio || now - ultAlertaLuz >= cada) {
      bool ok = (luzActual == LUZ_VERDE)
        ? solicitarAlerta(P_CRUCE, NPASOS(P_CRUCE), PRIO_LUZ)
        : solicitarAlerta(P_ESPERE, NPASOS(P_ESPERE), PRIO_LUZ);   // rojo y ambar
      if (ok) { ultAlertaLuz = now; luzAnunciada = luzActual; }
    }
  } else if (luzAnunciada != LUZ_DESCONOCIDA) {
    // El color anunciado ya no es confiable: cortarlo y avisar una sola vez
    if (bzActivo && bzPrio == PRIO_LUZ) silenciarBuzzer();
    if (solicitarAlerta(P_SIN_INFO, NPASOS(P_SIN_INFO), PRIO_LUZ)) luzAnunciada = LUZ_DESCONOCIDA;
  }

  // Mientras suena CRUCE no se intercala ningun otro aviso
  bool cruzando = vigente && luzActual == LUZ_VERDE;

  // 2) Peaton cercano (PIR)
  if (pirPendiente) {
    if (now - pirPendienteDesde > EXPIRA_PIR_MS) pirPendiente = false;
    else if (!cruzando && solicitarAlerta(P_PIR, NPASOS(P_PIR), PRIO_PIR)) pirPendiente = false;
  }

  // 3) Lluvia
  if (!datos.lluviaDetectada) lluviaAvisada = false;
  else if (!lluviaAvisada && !cruzando && solicitarAlerta(P_LLUVIA, NPASOS(P_LLUVIA), PRIO_LLUVIA)) lluviaAvisada = true;
}

// ============================================================
// MQTT: recepcion de {"luz","confianza","ts"}
// ============================================================
bool extraerTexto(const char* json, const char* clave, char* out, size_t cap) {
  char patron[32];
  snprintf(patron, sizeof(patron), "\"%s\"", clave);
  const char* p = strstr(json, patron);
  if (!p) return false;
  p = strchr(p + strlen(patron), ':');
  if (!p) return false;
  p = strchr(p, '"');
  if (!p) return false;
  p++;
  size_t i = 0;
  while (*p && *p != '"' && i < cap - 1) out[i++] = *p++;
  out[i] = 0;
  return true;
}

bool extraerNumero(const char* json, const char* clave, double* valor) {
  char patron[32];
  snprintf(patron, sizeof(patron), "\"%s\"", clave);
  const char* p = strstr(json, patron);
  if (!p) return false;
  p = strchr(p + strlen(patron), ':');
  if (!p) return false;
  char* fin;
  double v = strtod(p + 1, &fin);
  if (fin == p + 1) return false;
  *valor = v;
  return true;
}

void alRecibirMensaje(char* topic, byte* payload, unsigned int len) {
  char buf[256];
  if (len >= sizeof(buf)) len = sizeof(buf) - 1;
  memcpy(buf, payload, len);
  buf[len] = 0;

  Serial.print("[MQTT] Resultado: ");
  Serial.println(buf);

  char luzTxt[24];
  if (!extraerTexto(buf, "luz", luzTxt, sizeof(luzTxt))) return;

  double confianza = 0, ts = 0;
  extraerNumero(buf, "confianza", &confianza);
  bool hayTs = extraerNumero(buf, "ts", &ts);

  // Solo se acepta un resultado con ts, reciente y mas nuevo que el anterior
  static double ultimoTsMs = 0;
  if (!hayTs || ts <= 0) {
    Serial.println("[MQTT] Resultado sin ts, ignorado");
    return;
  }
  double tsMs = (ts > 1e11) ? ts : ts * 1000.0;     // acepta segundos o milisegundos
  time_t ahora = time(nullptr);
  if (ahora < 1700000000L || (ahora - (time_t)(tsMs / 1000.0)) > VIGENCIA_TS_S) {
    Serial.println("[MQTT] Resultado antiguo o sin hora, ignorado");
    return;
  }
  if (tsMs <= ultimoTsMs) {
    Serial.println("[MQTT] Resultado atrasado o repetido, ignorado");
    return;
  }
  ultimoTsMs = tsMs;

  Luz nueva = LUZ_DESCONOCIDA;
  if      (strncasecmp(luzTxt, "ROJ", 3) == 0)   nueva = LUZ_ROJO;
  else if (strncasecmp(luzTxt, "AMAR", 4) == 0)  nueva = LUZ_AMARILLO;
  else if (strncasecmp(luzTxt, "VERD", 4) == 0)  nueva = LUZ_VERDE;
  if (confianza < CONFIANZA_MIN) nueva = LUZ_DESCONOCIDA;

  luzActual = nueva;
  luzRecibidaMs = millis();
  Serial.print("[LUZ] ");
  Serial.println(nombreLuz(nueva));
}

// ============================================================
// RED (no bloqueante, salvo el handshake TLS al reconectar)
// ============================================================
void mantenerConexion() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - ultimoIntentoWiFi >= REINTENTO_MS) {
      ultimoIntentoWiFi = now;
      Serial.println("[WIFI] Conectando...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    return;
  }

  if (!mqttClient.connected()) {
    if (now - ultimoIntentoMQTT >= REINTENTO_MS) {
      ultimoIntentoMQTT = now;
      if (time(nullptr) < 1700000000L) {      // TLS necesita la hora (NTP)
        Serial.println("[NTP] Esperando hora...");
        return;
      }
      if (bzActivo && bzPrio == PRIO_LLUVIA) lluviaAvisada = false;
      silenciarBuzzer();                      // connect() bloquea: no dejar un tono pegado
      Serial.print("[MQTT] Conectando a AWS IoT... ");
      if (mqttClient.connect(MQTT_CLIENT)) {
        mqttClient.subscribe(TOPIC_SUB);
        Serial.println("OK");
        publicacionPendiente = true;
        motivoPublicacion = "Reconexion MQTT";
      } else {
        Serial.print("fallo, rc=");
        Serial.println(mqttClient.state());
      }
    }
  }
}

// ============================================================
// JSON PLANO + PUBLICACION
// ============================================================
void generarJSON(char* payload, size_t cap) {
  char dist[16];
  if (datos.objetoDetectado) snprintf(dist, sizeof(dist), "%d", (int)(datos.distancia_cm + 0.5));
  else                       snprintf(dist, sizeof(dist), "-1");    // sin objeto en 60 cm

  snprintf(payload, cap,
    "{\"deviceId\":\"%s\","
    "\"objeto_detectado\":%s,"
    "\"distancia_cm\":%s,"
    "\"estado_distancia\":\"%s\","
    "\"pir_calibrado\":%s,"
    "\"movimiento_detectado\":%s,"
    "\"detecciones\":%lu,"
    "\"lluvia_detectada\":%s,"
    "\"valor_analogico\":%d,"
    "\"lluvia_pct\":%d,"
    "\"estado_lluvia\":\"%s\","
    "\"uptime_ms\":%lu}",
    DEVICE_ID,
    datos.objetoDetectado ? "true" : "false",
    dist,
    estadoDistancia,
    datos.pirCalibrado ? "true" : "false",
    datos.movimiento ? "true" : "false",
    datos.detecciones,
    datos.lluviaDetectada ? "true" : "false",
    datos.lluviaAnalogico,
    datos.lluviaPct,
    estadoLluvia,
    millis());
}

void publicarTelemetria() {
  unsigned long now = millis();
  bool presencia = datos.movimiento || datos.objetoDetectado;
  unsigned long intervalo = presencia ? INTERVALO_PRESENCIA : INTERVALO_REPOSO;

  if (now - ultimaPublicacion < INTERVALO_MINIMO) return;   // el cambio queda pendiente
  if (now - ultimaPublicacion < intervalo && !publicacionPendiente) return;

  char payload[512];
  generarJSON(payload, sizeof(payload));

  Serial.print("[TELEMETRIA] ");
  Serial.print(motivoPublicacion);
  Serial.print(": ");
  Serial.println(payload);

  if (mqttClient.connected()) {
    if (!mqttClient.publish(TOPIC_PUB, payload)) Serial.println("[MQTT] publish FALLO");
  }

  ultimaPublicacion = now;
  publicacionPendiente = false;
  motivoPublicacion = "Publicacion periodica";
}

// ============================================================
// SETUP / LOOP
// ============================================================
// Al encender: primero CRUCE (agudo) y luego ESPERE (grave)
void demostrarSonidos() {
  for (int i = 0; i < 2; i++)
    for (size_t j = 0; j < NPASOS(P_CRUCE); j++) { ledcWriteTone(BUZZER_PIN, P_CRUCE[j].freq); delay(P_CRUCE[j].ms); }
  delay(800);
  for (int i = 0; i < 2; i++) {
    ledcWriteTone(BUZZER_PIN, P_ESPERE[0].freq); delay(P_ESPERE[0].ms);
    ledcWriteTone(BUZZER_PIN, 0); delay(REPETIR_ESPERE_MS - P_ESPERE[0].ms);
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(TRIG, OUTPUT);
  pinMode(ECHO, INPUT);
  pinMode(SENSOR_A0, INPUT);
  pinMode(SENSOR_D0, INPUT);
  pinMode(PIR_PIN, INPUT);

  // Actuadores (API LEDC de esp32 core 3.x)
  ledcAttachChannel(SERVO_PIN, 50, 16, SERVO_CANAL);
  servoAngulo(90);
  ledcAttachChannel(BUZZER_PIN, 2000, 10, BUZZER_CANAL);
  ledcWriteTone(BUZZER_PIN, 0);
  demostrarSonidos();

  // Red
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  net.setCACert(AWS_ROOT_CA);
  net.setCertificate(AWS_CERT);
  net.setPrivateKey(AWS_KEY);
  mqttClient.setServer(AWS_ENDPOINT, AWS_PORT);
  mqttClient.setBufferSize(768);       // el JSON supera los 256 bytes por defecto
  mqttClient.setKeepAlive(30);
  net.setHandshakeTimeout(5);          // segundos: limita la pausa al reconectar
  mqttClient.setSocketTimeout(5);
  mqttClient.setCallback(alRecibirMensaje);

  inicioCalibracion = millis();
  Serial.println("=== CONTROLADOR SEMAFORO IoT ===");
  Serial.println("[PIR] Calibrando durante 60 segundos...");
}

void loop() {
  mantenerConexion();
  mqttClient.loop();

  procesarPIR();
  procesarUltrasonico();
  procesarLluvia();

  clasificarDistancia();
  clasificarLluvia();
  detectarCambios();

  actualizarServo();
  gestionarAlertas();
  actualizarBuzzer();

  publicarTelemetria();
  delay(10);
}
