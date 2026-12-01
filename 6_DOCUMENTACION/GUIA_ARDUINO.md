# Guía del firmware de las placas ESP32

Describe el código que ya está en el repositorio y lo que la nube espera de cada placa. Para compilar y subir el código, sigue los pasos 8 y 9 del [README](../README.md).

Marcas usadas:

- **[AWS]** ya está desplegado así: el código debe cumplirlo.
- **[Código]** es lo que hace el firmware actual.
- **[Pendiente]** falta decidirlo o probarlo.

---

## 1. Qué hace el sistema

Un asistente para que una persona ciega cruce la calle:

- Avisa con **sonidos distintos** según el color del semáforo peatonal.
- Detecta **objetos hasta 60 cm** y los indica moviendo un **servomotor** (simula vibración).
- Detecta **peatones cercanos** (PIR) y lo avisa con el buzzer.
- Detecta **lluvia** y lo avisa con el buzzer.
- Muestra todo en una **página web de monitoreo**.

Es un **prototipo de apoyo**: no reemplaza el bastón ni a un guía.

## 2. Las dos placas

| | ESP32-CAM | ESP32 controlador |
|---|---|---|
| Código | `2_ESP32CAM/camara_aws/camara_aws.ino` | `3_ESP32CONTROLADOR/controlador_aws/controlador_aws.ino` |
| Tarea | Tomar fotos y enviarlas | Leer sensores, mover actuadores y recibir el resultado |
| Client ID **[AWS]** | `semaforo01-cam` | `semaforo01-ctrl` |
| Publica **[AWS]** | `semaforo/semaforo01/foto` | `semaforo/semaforo01/sensores` |
| Se suscribe **[AWS]** | a nada | `semaforo/semaforo01/resultado` |
| Certificados | `1_AWS/infra/certs/cam/` | `1_AWS/infra/certs/ctrl/` |
| Librería extra | `PubSubClient` | `PubSubClient` |

Las placas **no se comunican entre sí por cable**: todo pasa por AWS.

## 3. Recorrido de los datos

```
1. La ESP32-CAM toma una foto y la publica en .../foto
2. AWS IoT Core la recibe y llama a la Lambda analisis-semaforo
3. La Lambda envía la foto a Google Gemini: "¿qué luz está encendida?"
4. La Lambda publica la respuesta en .../resultado
5. El ESP32 controlador la recibe y hace sonar el buzzer

En paralelo:
a. El controlador lee sus sensores y publica en .../sensores
b. AWS guarda cada lectura 24 horas
c. La página web muestra la foto, la luz y los sensores
```

Entre la foto y el sonido pasan varios segundos (envío, análisis y regreso). **[Pendiente]** medir el tiempo real.

## 4. Conexión a AWS (ambas placas)

| Dato | Valor |
|---|---|
| Endpoint | salida `endpoint_iot` de Terraform (`TU_ENDPOINT-ats.iot.us-east-1.amazonaws.com`) |
| Puerto | `8883` |
| Protocolo | MQTT sobre TLS con certificados X.509 |
| Usuario y contraseña MQTT | no hay |
| WiFi | solo 2.4 GHz, con salida a internet por el puerto 8883 |
| Hora | se sincroniza por NTP antes de conectar (TLS la necesita) |

### 4.1 Los tres archivos de certificado

| Archivo | Qué es | Igual en ambas placas |
|---|---|---|
| `AmazonRootCA1.pem` | Permite comprobar que el servidor es Amazon | Sí |
| `certificado.pem.crt` | Identidad de la placa | **No** |
| `privada.pem.key` | Secreto de la placa | **No** |

Terraform los genera en `1_AWS/infra/certs/`. No los subas a GitHub ni a carpetas compartidas, y no los pegues en chats ni herramientas de IA.

### 4.2 Archivo `secrets.h` (uno por placa)

Cada carpeta de firmware tiene un `secrets.h.example`. Cópialo como `secrets.h` y complétalo. Los nombres de las variables **no son iguales** en las dos placas:

| Contenido | ESP32-CAM | ESP32 controlador |
|---|---|---|
| Red WiFi | `WIFI_SSID` | `WIFI_SSID` |
| Contraseña WiFi | `WIFI_PASSWORD` | `WIFI_PASS` |
| Endpoint y puerto | `AWS_ENDPOINT`, `AWS_PORT` | `AWS_ENDPOINT`, `AWS_PORT` |
| Amazon Root CA 1 | `AWS_ROOT_CA` | `AWS_ROOT_CA` |
| Certificado | `AWS_CERTIFICADO` | `AWS_CERT` |
| Llave privada | `AWS_LLAVE` | `AWS_KEY` |

Pega cada archivo PEM completo, sin espacios al inicio de las líneas.

### 4.3 Reglas de permisos **[AWS]**

Si una placa hace algo no permitido, AWS **la desconecta sin explicar el motivo**:

- Usar un Client ID distinto del suyo.
- Publicar o suscribirse en un topic que no le toca (incluido `semaforo/#`).
- Configurar *Last Will*, usar *retain* o Device Shadow.
- Tener dos dispositivos con el mismo Client ID a la vez: se expulsan entre sí. Ojo con dejar el simulador encendido.

## 5. ESP32 controlador

### 5.1 Pines **[Código]**

| Componente | Pin | Alimentación |
|---|---|---|
| HC-SR04 TRIG | GPIO5 | 5 V |
| HC-SR04 ECHO | GPIO18 (a través del TXS0108E) | 5 V |
| PIR HC-SR501 (OUT) | GPIO26 | 5 V |
| Lluvia FC-37 (AO) | GPIO34 (ADC1, funciona con WiFi) | 3.3 V |
| Lluvia FC-37 (DO) | GPIO27 | 3.3 V |
| Servo (señal) | GPIO13 | fuente de 5 V propia, GND común |
| Buzzer **pasivo** | GPIO23 | GND |

Los pines se cambian al inicio del `.ino`. **[Pendiente]** el diagrama final del equipo usa TRIG 26, ECHO 25 y PIR 27; si se cablea así, cambia solo esas constantes.

**Cuidado eléctrico:** el ECHO del HC-SR04 entrega 5 V y el ESP32 admite 3.3 V. Usa el TXS0108E, un divisor de resistencias o un HC-SR04P.

### 5.2 Qué publica **[Código]**

Topic `semaforo/semaforo01/sensores`, un JSON plano:

```json
{
  "deviceId": "semaforo01",
  "objeto_detectado": true,
  "distancia_cm": 35,
  "estado_distancia": "CERCA",
  "pir_calibrado": true,
  "movimiento_detectado": false,
  "detecciones": 4,
  "lluvia_detectada": false,
  "valor_analogico": 4000,
  "lluvia_pct": 2,
  "estado_lluvia": "SECO",
  "uptime_ms": 123456
}
```

| Campo | Cómo se calcula |
|---|---|
| `objeto_detectado` | lectura válida y de **60 cm o menos** |
| `distancia_cm` | mediana redondeada; `-1` si no hay objeto en 60 cm |
| `estado_distancia` | `MUY_CERCA` (< 20 cm), `CERCA` (20 a 39 cm) o `DESPEJADO` |
| `pir_calibrado` | `false` durante los primeros 60 s |
| `movimiento_detectado` | salida del PIR |
| `detecciones` | activaciones del PIR desde el encendido |
| `lluvia_detectada` | se activa con 10 % y se apaga por debajo de 7 % (histéresis) |
| `valor_analogico` | `analogRead(34)` promediado de 8 lecturas (0 a 4095) |
| `lluvia_pct` | `(4095 - valor) * 100 / 4095` |
| `estado_lluvia` | `SECO` (< 10 %), `LLOVIZNA` (10 a 39 %), `MODERADA` (40 a 69 %) o `FUERTE` (≥ 70 %) |

La página de monitoreo lee `distancia_cm`, `movimiento_detectado`, `lluvia_pct` y `valor_analogico`; el resto queda guardado para análisis. AWS añade `id`, `ts` y `ttl`: el firmware no los envía.

Los umbrales de distancia y lluvia son provisionales y se ajustan en la sección *REGLAS DEL PROYECTO* del `.ino`.

### 5.3 Cada cuánto publica **[Código]**

- Sin presencia: cada **10 s**.
- Con presencia (movimiento u objeto): cada **2 s**.
- Si cambia un booleano o una categoría de distancia o lluvia: de inmediato.
- Nunca más de una vez por segundo.
- Si pasan más de **30 s** sin datos, la web muestra "Sin conexión".

### 5.4 Cómo lee cada sensor **[Código]**

- **HC-SR04.** Una medición cada 60 ms con `pulseIn(ECHO, HIGH, 20000)`. Toma 5 lecturas, descarta las menores a 2 cm o mayores a 300 cm y usa la mediana si hay al menos 3 válidas. Solo informa objetos de 60 cm o menos.
- **PIR.** Espera 60 s de calibración al encender. Cada flanco de subida cuenta una detección y pide la alerta de peatón.
- **Lluvia.** Lee cada 500 ms. En el FC-37 el valor analógico **baja** con agua. Calibra con el sensor seco y mojado.

### 5.5 Qué recibe **[AWS]**

Topic `semaforo/semaforo01/resultado`:

```json
{"luz":"VERDE","confianza":0.93,"ts":1795500000000}
```

| Campo | Significado |
|---|---|
| `luz` | `ROJO`, `AMARILLO`, `VERDE` o `DESCONOCIDO` |
| `confianza` | 0.0 a 1.0 |
| `ts` | Hora, en **milisegundos** desde 1970, en que la nube recibió la foto |

La nube ya convierte en `DESCONOCIDO` cualquier respuesta con confianza menor a 0.7 o cualquier fallo.

### 5.6 Reglas de seguridad **[Código]**

Un "VERDE" equivocado o atrasado puede hacer que alguien cruce en rojo. El controlador:

1. Ignora resultados sin `ts`, con más de **8 s** de antigüedad o sin hora NTP.
2. Ignora resultados más viejos o iguales al último aceptado.
3. Trata como `DESCONOCIDO` la confianza menor a 0.7 y cualquier valor de `luz` que no reconozca.
4. Deja de anunciar un color a los **15 s** sin resultado nuevo o si se pierde la conexión MQTT, y avisa una vez con el sonido de "sin información".
5. Funciona sin internet para distancia, PIR y lluvia. Solo el color del semáforo depende de la nube.

### 5.7 Actuadores **[Código]**

**Buzzer** (requiere buzzer **pasivo**). Prioridad: semáforo > peatón (PIR) > lluvia. Una alerta no interrumpe a otra de igual o mayor prioridad, y mientras suena CRUCE no se intercala ningún otro aviso.

| Evento | Patrón | Repetición |
|---|---|---|
| VERDE (cruzar) | tictac agudo (2500 Hz, 5 pulsos de 70 ms) | cada 0.7 s |
| ROJO o AMARILLO (esperar) | un golpe grave (700 Hz, 250 ms) | cada 1.5 s |
| Sin información | tono muy grave y largo (500 Hz, 1.2 s) | una vez |
| Peatón cerca (PIR) | doble toque medio (1500 Hz) | por detección (caduca a los 3 s) |
| Lluvia | sirena grave-aguda | una vez, al empezar |

Al encender, el controlador reproduce el sonido de CRUCE y luego el de ESPERE para que la persona los reconozca.

**Servo.** Si hay un objeto a 60 cm o menos, oscila entre 70° y 110°. El periodo va de 60 ms (objeto a 20 cm o menos) a 300 ms (objeto a 60 cm). Sin objeto, vuelve a 90°.

El buzzer y el servo usan canales LEDC distintos para que el tono no altere los 50 Hz del servo. Todo se controla con `millis()`, sin `delay()` largos.

### 5.8 Compilación

| Opción | Valor |
|---|---|
| Núcleo | *esp32 by Espressif Systems* 3.x (usa la API `ledcAttachChannel`) |
| Placa | ESP32 Dev Module |
| Librería | `PubSubClient` (Nick O'Leary). No usa ArduinoJson ni ESP32Servo |
| Monitor serie | 115200 baudios |

El buffer MQTT se amplía a 768 bytes porque el JSON supera los 256 por defecto.

## 6. ESP32-CAM

Los requisitos completos están en **[CONTEXTO.md](CONTEXTO.md)**. Resumen de lo que hace el código:

- Publica los **bytes del JPEG tal cual** en `semaforo/semaforo01/foto`, sin JSON ni base64, con `beginPublish` / `write` / `endPublish`.
- QVGA 320×240, `jpeg_quality` 12. Si la foto pasa de 60 KB, la recaptura más comprimida hasta 3 veces. La nube descarta más de 100 KB.
- Una foto cada **10 s** (`INTERVALO_MS`, mínimo 5 s). Más de 150 s sin foto = "Sin conexión" en la web.
- No se suscribe a nada.
- Reconecta WiFi y MQTT sola y se reinicia si pasa 5 minutos sin enviar.

## 7. Cómo probar, paso a paso

1. **Sensores sin internet:** mira las lecturas en el monitor serie (115200).
2. **Actuadores:** escucha la demostración de sonidos al encender y acerca un objeto para mover el servo.
3. **WiFi y hora:** confirma la conexión y que NTP da la fecha correcta.
4. **MQTT:** en la consola de AWS, *IoT Core → MQTT test client → Subscribe* a `semaforo/#`. Los mensajes deben aparecer.
5. **Recepción:** desde el mismo cliente, publica en `semaforo/semaforo01/resultado`:
   ```json
   {"luz":"VERDE","confianza":0.95,"ts":PON_AQUI_LA_HORA_EN_MS}
   ```
   Con una hora antigua, la placa **debe ignorarlo**.
6. **Web:** abre la URL de `terraform -chdir=1_AWS/infra output -raw url_monitoreo`.
7. **Todo junto:** cámara frente a una imagen de semáforo.
8. **Fallos:** apaga el WiFi y confirma que no se sigue indicando VERDE.

## 8. Errores frecuentes

| Síntoma | Qué revisar |
|---|---|
| `mqtt.state()` = -2 | Certificados mal copiados o de la otra placa, hora sin sincronizar o puerto 8883 bloqueado |
| Conecta y se cae enseguida | Client ID, topic no permitido o dos equipos con el mismo ID |
| `publish` devuelve `false` | Sin conexión o mensaje mayor que el buffer |
| La web no muestra los sensores | Topic mal escrito o nombres de campos cambiados |
| El ESP32 se reinicia al mover el servo | El servo necesita fuente propia |
| Distancia siempre -1 | Pines equivocados, ECHO sin adaptar o nada a 60 cm |
| Siempre llega `DESCONOCIDO` | Foto poco clara o falta la API key de Gemini en AWS |
| No compila `ledcAttachChannel` | Núcleo ESP32 2.x: actualiza a 3.x |

## 9. Pendientes

1. Pines definitivos del HC-SR04 y del PIR (código actual o diagrama final).
2. Cómo sabe la cámara que hay actividad (el diseño pedía 5 s con actividad y 60 s en reposo; el código usa 10 s fijos).
3. Ajustar umbrales de distancia (20 y 40 cm) y lluvia en la calle.
4. Medir el tiempo real entre foto y sonido, y revisar el límite de 8 s.

## 10. Estado actual

- La nube está desplegada.
- El firmware de las dos placas está escrito. La versión del controlador incluye correcciones que **todavía no se han compilado ni probado en la placa**.
- El flujo completo con hardware real está **pendiente de probar**. Si algo no coincide con esta guía, avisa: puede que haya que ajustar el código o el lado de AWS.
