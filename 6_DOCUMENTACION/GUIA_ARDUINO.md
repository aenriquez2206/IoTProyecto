# Guía completa para programar las placas ESP32

Para quien escribe el código Arduino. No necesitas saber de AWS: aquí está todo lo que la nube espera de las placas.

Cada dato lleva una de estas marcas cuando hace falta:

- **[AWS]** ya está desplegado así: el código debe cumplirlo.
- **[Diseño]** viene del documento del equipo.
- **[Propuesta]** es una sugerencia sin acordar: confírmala con el equipo.

---

## 1. Qué estamos construyendo

Un asistente para que una persona ciega cruce la calle:

- Avisa con **sonidos distintos** según el color del semáforo peatonal.
- Detecta **objetos** hasta 60 cm y los indica moviendo un **servomotor** (simula vibración).
- Detecta **peatones cercanos** (movimiento) y lo avisa con el buzzer.
- Detecta **lluvia** y pide más cuidado con el buzzer.
- Muestra todo en una **página web de monitoreo**.

Es un **prototipo de apoyo**: no reemplaza el bastón ni a un guía.

## 2. Las dos placas

| | ESP32-CAM | ESP32 controlador |
|---|---|---|
| Tarea | Solo tomar fotos y enviarlas | Leer sensores, mover actuadores, recibir el resultado |
| Client ID **[AWS]** | `semaforo01-cam` | `semaforo01-ctrl` |
| Publica **[AWS]** | `semaforo/semaforo01/foto` | `semaforo/semaforo01/sensores` |
| Se suscribe **[AWS]** | a nada | `semaforo/semaforo01/resultado` |
| Certificados | `certs/cam/` | `certs/ctrl/` |

Las dos placas **no se comunican entre sí por cable**: todo pasa por AWS.

## 3. El recorrido completo

```
1. ESP32-CAM toma una foto y la publica en .../foto
2. AWS IoT Core la recibe y llama a una función (Lambda)
3. La función envía la foto a Google Gemini: "¿qué luz está encendida?"
4. La función publica la respuesta en .../resultado
5. El ESP32 controlador la recibe y hace sonar el buzzer

En paralelo:
a. El controlador lee sus sensores y publica en .../sensores
b. AWS guarda cada lectura 24 horas
c. La página web muestra la foto, la luz y los sensores
```

La respuesta no es instantánea: entre la foto y el sonido pasan varios segundos (envío, análisis y regreso). Todavía no se ha medido.

## 4. Conexión a AWS (ambas placas)

| Dato | Valor |
|---|---|
| Endpoint | `TU_ENDPOINT-ats.iot.us-east-1.amazonaws.com` |
| Puerto | `8883` |
| Protocolo | MQTT sobre TLS con certificados |
| Usuario y contraseña MQTT | no hay |
| WiFi | solo 2.4 GHz, con salida a internet por el puerto 8883 |

### 4.1 Qué son los tres archivos

| Archivo | Qué es | Igual en ambas | Función en Arduino |
|---|---|---|---|
| `AmazonRootCA1.pem` | Permite comprobar que el servidor es Amazon | Sí | `setCACert()` |
| `certificado.pem.crt` | Identidad de la placa | **No** | `setCertificate()` |
| `privada.pem.key` | Secreto de la placa | **No** | `setPrivateKey()` |

El dueño del proyecto te los entrega por un **medio privado**. No los subas a GitHub ni a carpetas compartidas, y no los pegues en chats ni herramientas de IA.

### 4.2 Archivo `secrets.h` (uno por placa)

```cpp
#pragma once
const char *WIFI_SSID     = "TU_RED";
const char *WIFI_PASSWORD = "TU_CONTRASENA";
const char *AWS_ENDPOINT  = "TU_ENDPOINT-ats.iot.us-east-1.amazonaws.com";
const uint16_t AWS_PORT   = 8883;

const char AWS_ROOT_CA[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)EOF";

const char AWS_CERTIFICADO[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
...
-----END CERTIFICATE-----
)EOF";

const char AWS_LLAVE[] PROGMEM = R"EOF(
-----BEGIN RSA PRIVATE KEY-----
...
-----END RSA PRIVATE KEY-----
)EOF";
```

Copia cada archivo completo, sin espacios al inicio de las líneas.

### 4.3 Reglas de permisos **[AWS]**

Si una placa hace algo no permitido, AWS **la desconecta sin explicar el motivo**:

- Usar un Client ID distinto del suyo.
- Publicar o suscribirse en un topic que no le toca (incluido `semaforo/#`).
- Configurar *Last Will*, usar *retain* o Device Shadow.
- Tener dos dispositivos con el mismo Client ID a la vez: se expulsan entre sí. Ojo con dejar el simulador encendido.

## 5. ESP32 controlador

### 5.1 Pines **[Diseño]**

| Componente | Pin del ESP32 | Alimentación |
|---|---|---|
| Servo (señal) | GPIO13 | fuente de 5 V propia, GND común |
| PIR HC-SR501 (OUT) | GPIO27 | 5 V |
| Lluvia FC-37 (AO) | GPIO34 | 3.3 V |
| Buzzer | GPIO23 | GND |
| HC-SR04 | **ver abajo** | 5 V |

**Pendiente: el documento del equipo tiene dos versiones del HC-SR04.** Pregunta cuál está cableada antes de programar:

| Versión | TRIG | ECHO | Nota |
|---|---|---|---|
| Tabla general y Wokwi | GPIO26 | GPIO25 | Sin adaptador de nivel en el diagrama |
| Con TXS0108E | GPIO5 | GPIO18 | Tiene código de prueba; GPIO5 influye en el arranque |

**Cuidado eléctrico:** el ECHO del HC-SR04 entrega 5 V y el ESP32 admite 3.3 V. Usa el TXS0108E, un divisor de resistencias o un HC-SR04P.

### 5.2 Qué publicar **[AWS]**

Topic: `semaforo/semaforo01/sensores`. Un objeto JSON plano:

```json
{
  "distancia_cm": 80,
  "objeto_detectado": true,
  "movimiento_detectado": false,
  "lluvia_detectada": false,
  "valor_analogico": 4000,
  "lluvia_pct": 3
}
```

| Campo | Tipo | Cómo se calcula |
|---|---|---|
| `distancia_cm` | entero | Distancia del HC-SR04. `-1` si no hay lectura válida |
| `objeto_detectado` | booleano | `true` si la lectura es válida y es de 60 cm o menos **[Diseño]** |
| `movimiento_detectado` | booleano | Salida del PIR |
| `lluvia_detectada` | booleano | `true` si `lluvia_pct` es 10 o más **[Propuesta]** |
| `valor_analogico` | entero 0 a 4095 | `analogRead(34)` sin modificar |
| `lluvia_pct` | entero 0 a 100 | Porcentaje de humedad calculado |

- Los nombres deben ser **exactos** (minúsculas y guion bajo).
- Usa `true`/`false` y números, no textos como `"true"` u `"80"`.
- **No envíes** `id`, `ts` ni `ttl`: los añade AWS.

### 5.3 Cada cuánto publicar **[Diseño]**

- Sin presencia: cada **10 s**.
- Con presencia: cada **2 s**.
- Si algo cambia: de inmediato.
- Si pasan más de **30 s** sin datos, la web muestra "Sin conexión".

**[Propuesta]** "Presencia" = `movimiento_detectado` u `objeto_detectado`. Un "cambio" = cambia un booleano o la categoría de distancia o lluvia (no cada centímetro). No publiques más de una vez cada 500 ms.

### 5.4 Cómo leer cada sensor

**HC-SR04.** Pulso de 10 µs en TRIG y medir ECHO con `pulseIn(ECHO, HIGH, 20000)`. Distancia = `duración * 0.0343 / 2`. El código de prueba del equipo toma 5 lecturas, descarta las menores a 2 cm o mayores a 300 cm y usa la mediana si hay al menos 3 válidas.

**PIR.** `digitalRead(27)`. Tras encenderlo necesita un tiempo de calentamiento (alrededor de un minuto). Si el dispositivo se lleva puesto, el propio movimiento puede dispararlo: pruébalo.

**Lluvia.** En el FC-37 el valor analógico **baja** cuando hay agua. Punto de partida: `lluvia_pct = constrain(map(valor, 4095, 0, 0, 100), 0, 100)`. Calibra con el sensor seco y mojado.

Categorías que muestra la web **[Diseño]**:

| Distancia | Texto | | Lluvia | Texto |
|---|---|---|---|---|
| menos de 20 cm | Muy cerca | | 0 a 9 % | Seco |
| 20 a 39 cm | Cerca | | 10 a 39 % | Llovizna |
| 40 cm o más (o nada hasta 60 cm) | Despejado | | 40 a 69 % | Moderada |
| | | | 70 % o más | Fuerte |

Los límites de distancia son provisionales. El rango máximo es 60 cm (OE2).

### 5.5 Qué se recibe **[AWS]**

Topic: `semaforo/semaforo01/resultado`

```json
{"luz":"VERDE","confianza":0.93,"ts":1795500000000}
```

| Campo | Significado |
|---|---|
| `luz` | `ROJO`, `AMARILLO`, `VERDE` o `DESCONOCIDO` |
| `confianza` | 0.0 a 1.0 |
| `ts` | Hora, en **milisegundos** desde 1970, en que la nube recibió la foto |

La nube ya convierte en `DESCONOCIDO` cualquier respuesta con confianza menor a 0.7 o cualquier fallo. `ts` no cabe en 32 bits: léelo como `long long`.

### 5.6 Reglas de seguridad (lo más importante)

Un "VERDE" equivocado o atrasado puede hacer que alguien cruce en rojo.

1. **[Diseño]** `DESCONOCIDO` = sonido de **no cruzar**.
2. **[Propuesta]** Sincroniza la hora por NTP y calcula `edad = ahora_ms - ts`. Si `edad` supera 8000 ms, ignora el mensaje.
3. **[Propuesta]** Si no hay hora sincronizada, no anuncies VERDE.
4. **[Propuesta]** Sin WiFi, sin MQTT o sin resultado válido por 15 s: dejar de indicar el último color y avisar "sin información".
5. Nunca repitas el sonido de VERDE a partir de un dato guardado.
6. Cualquier valor de `luz` que no reconozcas se trata como `DESCONOCIDO`.

### 5.7 Actuadores

**Buzzer.** El diseño pide sonidos distintos y una prioridad, pero **no define cuáles**. **[Propuesta]**:

| Prioridad | Evento | Patrón |
|---|---|---|
| 1 | ROJO, AMARILLO o DESCONOCIDO (no cruzar) | pitidos largos y graves |
| 2 | VERDE (cruzar) | pitidos cortos y rápidos |
| 3 | Peatón cerca (PIR) | dos pitidos agudos |
| 4 | Lluvia (al empezar) | tres pitidos medios |

Para tonos distintos hace falta un buzzer **pasivo**; con uno activo, distingue solo por el ritmo.

**Servo.** Se mueve cuando hay un objeto a 60 cm o menos. **[Propuesta]** oscilar entre dos ángulos, más rápido cuanto más cerca.

El buzzer y el servo deben funcionar **con la lógica local**, aunque no haya internet (distancia, PIR y lluvia). Solo el color del semáforo depende de la nube.

**No uses `delay()` largos:** usa `millis()` para que los sonidos y el servo no bloqueen MQTT.

### 5.8 Librerías

`WiFi.h`, `WiFiClientSecure.h`, `PubSubClient`, `ArduinoJson` (versión 7) y `ESP32Servo`. Comprueba que `tone()` y el servo funcionen a la vez.

### 5.9 Esqueleto de conexión (sin compilar ni probar)

```cpp
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <sys/time.h>
#include "secrets.h"

const char *ENDPOINT  = "TU_ENDPOINT-ats.iot.us-east-1.amazonaws.com";
const char *CLIENT_ID = "semaforo01-ctrl";
const char *T_SENSORES  = "semaforo/semaforo01/sensores";
const char *T_RESULTADO = "semaforo/semaforo01/resultado";

WiFiClientSecure red;
PubSubClient mqtt(red);
unsigned long ultimoIntento = 0;

long long ahoraMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void alRecibir(char *topic, byte *payload, unsigned int largo) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, largo)) return;      // JSON inválido
  const char *luz = doc["luz"] | "DESCONOCIDO";
  long long ts = doc["ts"] | 0LL;
  long long ahora = ahoraMs();
  bool horaValida = ahora > 1700000000000LL;
  if (!horaValida || ahora - ts > 8000) return;          // atrasado o sin hora
  Serial.println(luz);                                   // aquí: patrón del buzzer
}

void setup() {
  Serial.begin(115200);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  configTime(0, 0, "pool.ntp.org");
  red.setCACert(AWS_ROOT_CA);
  red.setCertificate(AWS_CERTIFICADO);
  red.setPrivateKey(AWS_LLAVE);
  mqtt.setServer(ENDPOINT, 8883);
  mqtt.setBufferSize(512);                               // por defecto 256: justo
  mqtt.setCallback(alRecibir);
}

void mantenerConexion() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (millis() - ultimoIntento < 5000) return;
  ultimoIntento = millis();
  if (mqtt.connect(CLIENT_ID)) mqtt.subscribe(T_RESULTADO, 1);
  else Serial.println(mqtt.state());
}

void publicarSensores(int distancia, bool movimiento, int analogico, int lluviaPct) {
  JsonDocument doc;
  doc["distancia_cm"] = distancia;
  doc["objeto_detectado"] = distancia >= 0 && distancia <= 60;
  doc["movimiento_detectado"] = movimiento;
  doc["lluvia_detectada"] = lluviaPct >= 10;
  doc["valor_analogico"] = analogico;
  doc["lluvia_pct"] = lluviaPct;
  char mensaje[256];
  serializeJson(doc, mensaje);
  mqtt.publish(T_SENSORES, mensaje);
}

void loop() {
  mantenerConexion();
  mqtt.loop();
  // leer sensores, decidir cuándo publicar y manejar actuadores con millis()
}
```

## 6. ESP32-CAM

Los detalles y el código de envío están en **[CONTEXTO.md](CONTEXTO.md)**. Resumen:

- Publicar los **bytes del JPEG tal cual** en `semaforo/semaforo01/foto`. Sin JSON ni base64.
- QVGA 320×240, `jpeg_quality` 12, máximo 60 KB (la nube descarta más de 100 KB).
- Como mínimo 5 s entre fotos; más de 150 s sin foto = "Sin conexión".
- No suscribirse a nada.
- Enviar con `beginPublish` / `write` / `endPublish`, porque la foto no cabe en el buffer.
- **Pendiente:** el diseño dice 5 s con actividad y 60 s en reposo, pero la cámara no tiene cómo saber si hay actividad. **[Propuesta]** intervalo fijo de 10 s.
- Con fotos cada 10 s y el límite de 8 s de edad del resultado, comprueba cuánto tarda de verdad la respuesta.

## 7. Cómo probar, paso a paso

1. **Sensores sin internet:** imprime las lecturas por el monitor serie (115200).
2. **Actuadores:** prueba cada sonido y el servo.
3. **WiFi y hora:** confirma la conexión y que NTP da la fecha correcta.
4. **MQTT:** en la consola de AWS, *IoT Core → MQTT test client → Subscribe* a `semaforo/#`. Tus mensajes deben aparecer.
5. **Recepción:** desde el mismo cliente, publica en `semaforo/semaforo01/resultado`:
   ```json
   {"luz":"VERDE","confianza":0.95,"ts":PON_AQUI_LA_HORA_EN_MS}
   ```
   Con una hora antigua, la placa **debe ignorarlo**.
6. **Web:** abre <https://TU_API_ID.execute-api.us-east-1.amazonaws.com/>.
7. **Todo junto:** cámara frente a una imagen de semáforo.
8. **Fallos:** apaga el WiFi y confirma que no se sigue indicando VERDE.

El acceso a la consola lo tiene el dueño de la cuenta, y el laboratorio debe estar iniciado.

## 8. Errores frecuentes

| Síntoma | Qué revisar |
|---|---|
| `mqtt.state()` = -2 | Certificados mal copiados o cruzados, hora, o puerto 8883 bloqueado |
| Conecta y se cae enseguida | Client ID, topic no permitido o dos equipos con el mismo ID |
| `publish` devuelve `false` | Sin conexión o mensaje mayor que el buffer |
| La web no muestra los sensores | JSON inválido, nombres distintos o topic mal escrito |
| El ESP32 se reinicia al mover el servo | El servo necesita fuente propia |
| Distancia siempre -1 | Pines equivocados o ECHO sin adaptar |
| Siempre llega `DESCONOCIDO` | Foto poco clara o falta la API key de Gemini en AWS |

## 9. Lo que falta decidir en equipo

1. Pines del HC-SR04.
2. Cómo sabe la cámara que hay actividad.
3. Sonidos y prioridad del buzzer.
4. Tiempo máximo para aceptar un resultado.
5. Movimiento del servo y buzzer activo o pasivo.

## 10. Estado actual

La nube está desplegada y la página web respondía al comprobarla. **Los envíos de sensores y de fotos desde un dispositivo todavía no se han probado**, así que si algo no coincide con esta guía, avisa: puede que haya que ajustar el lado de AWS.
