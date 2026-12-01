# Contexto: firmware de la ESP32-CAM para enviar fotos a AWS

## Objetivo

Escribir el firmware (Arduino) de una **ESP32-CAM AI Thinker** (OV2640, con PSRAM) que tome fotos de un semáforo peatonal y las publique por **MQTT sobre TLS** en **AWS IoT Core**. La parte de AWS **ya está desplegada**: el firmware debe adaptarse a ella.

Es parte de un asistente para personas ciegas (demo universitaria). La cámara **solo envía fotos**. El resultado lo recibe otra placa (el ESP32 controlador).

## Conexión

| Dato | Valor |
|---|---|
| Endpoint | `TU_ENDPOINT-ats.iot.us-east-1.amazonaws.com` |
| Puerto | `8883` (MQTT con TLS mutuo) |
| Región | `us-east-1` |
| Client ID | `semaforo01-cam` (exacto) |
| Thing | `semaforo01-cam` |
| Usuario y contraseña MQTT | no se usan |
| WiFi | solo 2.4 GHz |

La autenticación es con certificado X.509 y necesita tres archivos PEM:

| Archivo | De dónde sale | Uso en `WiFiClientSecure` |
|---|---|---|
| Amazon Root CA 1 | <https://www.amazontrust.com/repository/AmazonRootCA1.pem> | `setCACert()` |
| Certificado del dispositivo | `1_AWS/infra/certs/cam/certificado.pem.crt` | `setCertificate()` |
| Llave privada | `1_AWS/infra/certs/cam/privada.pem.key` | `setPrivateKey()` |

No usar los de `1_AWS/infra/certs/ctrl/`: son de la otra placa.

## Qué publicar

| Propiedad | Valor |
|---|---|
| Topic | `semaforo/semaforo01/foto` |
| Payload | **Los bytes del JPEG tal cual** (`fb->buf`, `fb->len`) |
| QoS | 0 o 1 |
| Retain | `false` |

**No** enviar JSON, **no** convertir a base64 y **no** partir la foto en varios mensajes. AWS hace la conversión a base64 y toma el id del dispositivo del topic. Un mensaje MQTT = una foto completa.

### Requisitos de la imagen

| Regla | Valor |
|---|---|
| Formato | JPEG (empieza con `FF D8`) |
| Resolución | QVGA 320×240 |
| `jpeg_quality` | 12 |
| Peso objetivo | 8 a 25 KB |
| Máximo en la cámara | 60 KB; si lo supera, recapturar con más compresión (número de calidad más alto), hasta 3 veces |
| Máximo que acepta la Lambda | 100 KB (102400 bytes); lo que pase se descarta |
| Máximo de AWS IoT | 128 KB por mensaje |

### Frecuencia

- Mínimo 5 s entre fotos. El diseño prevé 5 s con actividad y 60 s en reposo.
- El monitoreo web marca la cámara "Sin conexión" si pasan más de **150 s** sin foto.
- **Pendiente:** no está definido cómo sabe la cámara que hay actividad. Por ahora usar un intervalo fijo en una constante `INTERVALO_MS` (propuesta para la demo: `10000`).
- Cada foto genera una llamada a Gemini y consume cuota: no publicar en bucle sin pausa.

## Restricciones de permisos (importante)

La política de este certificado **solo** permite:

- `iot:Connect` con el client ID `semaforo01-cam`
- `iot:Publish` en `semaforo/semaforo01/foto`

Cualquier otra cosa hace que AWS IoT **rechace o corte la conexión**. Por lo tanto, el firmware:

- no debe suscribirse a ningún topic (tampoco a `resultado`);
- no debe publicar mensajes de estado en otros topics;
- no debe configurar *Last Will*;
- no debe usar *retain*;
- no debe usar Device Shadow.

## Qué pasa en AWS después

1. La regla `regla_foto` ejecuta `SELECT encode(*, 'base64') AS imagen, topic(2) AS id FROM 'semaforo/+/foto'`.
2. La Lambda `analisis-semaforo` valida tamaño y cabecera JPEG, y consulta a Gemini.
3. Publica en `semaforo/semaforo01/resultado`: `{"luz":"ROJO|AMARILLO|VERDE|DESCONOCIDO","confianza":0.93,"ts":1795500000000}`.
4. Guarda la última foto en DynamoDB, que se ve en <https://TU_API_ID.execute-api.us-east-1.amazonaws.com/>.

## Entorno de compilación

| Opción | Valor |
|---|---|
| IDE | Arduino IDE 1.8.19 |
| Núcleo | esp32 by Espressif Systems 3.3.11 |
| Placa | AI Thinker ESP32-CAM |
| CPU / Flash | 240 MHz / 80 MHz, modo DIO |
| Partición | Huge APP (3MB No OTA/1MB SPIFFS) |
| Monitor serie | 115200 baudios |

## Código existente

El proyecto `CameraWebServer_proyecto` ya inicializa la cámara y el WiFi, pero solo levanta un servidor web local: **no envía nada a AWS**.

- Reutilizar `board_config.h` y `camera_pins.h` (modelo `CAMERA_MODEL_AI_THINKER`).
- Cambiar `FRAMESIZE_HVGA` por `FRAMESIZE_QVGA`, tanto en `config.frame_size` como en `set_framesize`.
- El servidor web (`app_httpd.cpp`, `camera_index.h`) no se necesita para enviar a AWS.

## Recomendaciones de implementación

- Librerías: `WiFi.h`, `WiFiClientSecure.h`, `esp_camera.h` y `PubSubClient`.
- `PubSubClient` trae un buffer de 256 bytes: `publish()` normal **falla** con una foto. Enviar por partes dentro de un solo mensaje (publica con QoS 0):

```cpp
bool ok = mqtt.beginPublish("semaforo/semaforo01/foto", fb->len, false);
size_t enviado = 0;
while (ok && enviado < fb->len) {
  size_t bloque = min((size_t)1024, fb->len - enviado);
  size_t n = mqtt.write(fb->buf + enviado, bloque);
  if (n == 0) ok = false;
  enviado += n;
}
if (ok) ok = mqtt.endPublish();
else mqtt.disconnect();   // un mensaje a medias deja la conexión inservible
esp_camera_fb_return(fb); // devolver siempre el buffer
```

- Usar `config.grab_mode = CAMERA_GRAB_LATEST` con `fb_count = 2`, para no enviar un cuadro viejo.
- Sincronizar la hora por NTP antes de conectar por TLS.
- Reconectar WiFi y MQTT automáticamente, sin bloquear para siempre.
- Llamar a `mqtt.loop()` con frecuencia para mantener la conexión.
- Registrar por serie: tamaño de cada foto, resultado del envío y `mqtt.state()` si falla.

## Secretos

Poner WiFi, certificado y llave en un archivo `secrets.h` aparte, que **no se sube** a Drive ni a Git. No pegar la llave privada en chats ni en herramientas de IA: generar el código con marcadores y completarlos a mano.

```cpp
#pragma once
const char *WIFI_SSID     = "TU_RED";
const char *WIFI_PASSWORD = "TU_CONTRASENA";

const char AWS_ROOT_CA[]     PROGMEM = R"EOF(PEGAR AmazonRootCA1.pem)EOF";
const char AWS_CERTIFICADO[] PROGMEM = R"EOF(PEGAR certificado.pem.crt)EOF";
const char AWS_LLAVE[]       PROGMEM = R"EOF(PEGAR privada.pem.key)EOF";
```

## Cómo saber que funciona

1. En la consola: *IoT Core → MQTT test client → Subscribe* a `semaforo/#`. Debe llegar la foto (se ve como datos ilegibles, es normal) y luego el resultado.
2. El monitoreo web muestra la foto y "Cámara: Conectada".
3. Si no hay resultado, revisar en CloudWatch `/aws/lambda/analisis-semaforo` y `/aws/iot/semaforo-iot/errores-reglas`.

| Síntoma | Causa probable |
|---|---|
| No conecta (`mqtt.state()` = -2) | Certificados mal pegados, certificado de la otra placa o red que bloquea el puerto 8883 |
| Conecta y se desconecta enseguida | Client ID distinto, o publicación o suscripción no permitida |
| Publica pero no pasa nada | Topic mal escrito, no es JPEG o supera 100 KB |
| Siempre `DESCONOCIDO` con confianza 0 | API key de Gemini sin guardar o inválida (ver logs de la Lambda) |
