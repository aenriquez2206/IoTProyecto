# IoTProyecto: asistente de semáforo para personas ciegas

Prototipo IoT universitario que ayuda a una persona ciega a cruzar la calle. Una **ESP32-CAM** fotografía el semáforo peatonal. **AWS** analiza la foto con **Google Gemini** y devuelve el color de la luz. Un **ESP32 controlador** recibe ese resultado y avisa con sonidos (buzzer). También vigila el entorno: objetos cercanos (HC-SR04, hasta **60 cm**, con servomotor que simula vibración), peatones (PIR) y lluvia (FC-37). Un dashboard web muestra la telemetría.

> Es una **demo académica**: no reemplaza bastón ni perro guía. El monitoreo web no tiene autenticación.

## Objetivos

1. Indicar con sonidos distintos cuándo cruzar según el color del semáforo (buzzer).
2. Detectar objetos en un rango de **hasta 60 cm** y avisar con un servomotor que simula vibración.
3. Detectar movimiento humano cercano (PIR) y avisar con el buzzer.
4. Detectar lluvia y avisar para caminar con más cuidado.
5. Mostrar la telemetría de los sensores en un dashboard en AWS.

## Arquitectura

```
 ESP32-CAM ──foto JPEG──►  AWS IoT Core  ──regla──► Lambda analisis-semaforo ──► Gemini
                         (MQTT/TLS 8883)                    │
                               ▲  │                         ├─► DynamoDB (última foto/lecturas)
                 resultado     │  │ sensores                └─► publica semaforo/{id}/resultado
                               │  ▼
 ESP32 controlador ◄───────────┘  regla ──► DynamoDB ◄── Lambda monitoreo-web ◄── API Gateway ◄── Navegador
 (HC-SR04, PIR, FC-37, buzzer, servo)
```

![Arquitectura](6_DOCUMENTACION/arquitectura-semaforo-iot-v3.png)

Fuente editable: [6_DOCUMENTACION/arquitectura-semaforo-iot-v3.drawio](6_DOCUMENTACION/arquitectura-semaforo-iot-v3.drawio) (se abre con [draw.io](https://app.diagrams.net)).

| Topic MQTT | Quién publica | Quién se suscribe | Contenido |
|---|---|---|---|
| `semaforo/semaforo01/foto` | ESP32-CAM | regla IoT → Lambda | bytes JPEG (máx. 100 KB) |
| `semaforo/semaforo01/sensores` | ESP32 controlador | regla IoT → DynamoDB | JSON de sensores |
| `semaforo/semaforo01/resultado` | Lambda | ESP32 controlador | `{"luz":"VERDE","confianza":0.93,"ts":...}` |

## Estructura del repositorio

```
IoTProyecto/
├── 1_AWS/                       Nube (Terraform + Lambdas)
│   ├── infra/                   *.tf, terraform.tfvars.example, certs/ (generada)
│   └── lambdas/
│       ├── analisis_semaforo/   Analiza la foto con Gemini y publica el resultado
│       └── monitoreo_web/       Página de monitoreo servida por API Gateway
├── 2_ESP32CAM/camara_aws/       Firmware de la cámara (Arduino)
├── 3_ESP32CONTROLADOR/controlador_aws/  Firmware del controlador (Arduino)
├── 4_DASHBOARD/                 Dashboard estático alternativo (modo demo / AWS) y propuestas
├── 5_SIMULADOR/                 Simula las dos placas para probar sin hardware
└── 6_DOCUMENTACION/             Explicación técnica, guía de Arduino, contexto y diagrama
```

Cada carpeta tiene lo necesario para su parte. Los secretos **no** están en el repositorio. En su lugar hay plantillas `*.example`.

| Archivo real (no se sube) | Plantilla incluida |
|---|---|
| `1_AWS/infra/terraform.tfvars` | `terraform.tfvars.example` |
| `2_ESP32CAM/camara_aws/secrets.h` | `secrets.h.example` |
| `3_ESP32CONTROLADOR/controlador_aws/secrets.h` | `secrets.h.example` |
| `1_AWS/infra/certs/**` | se genera con `terraform apply` |
| API key de Gemini | se guarda en AWS Secrets Manager |

## Requisitos

| Herramienta | Versión |
|---|---|
| Terraform | ≥ 1.9 |
| Python | 3.11+ (solo para el simulador) |
| Arduino IDE | 1.8.19 (o 2.x) |
| Núcleo ESP32 | *esp32 by Espressif Systems* 3.x (probado con 3.3.11) |
| Librería Arduino | `PubSubClient` (Nick O'Leary) |
| Cuenta AWS | propia o AWS Academy (voclabs) |
| API key de Gemini | creada en Google AI Studio |

Hardware: ESP32-CAM AI Thinker (OV2640, con PSRAM), ESP32 DevKit, HC-SR04, PIR HC-SR501, FC-37, buzzer pasivo, servomotor SG90, programador FTDI o placa ESP32-CAM-MB.

## Paso a paso para reproducirlo

### 1. Clonar

```powershell
git clone https://github.com/aenriquez2206/IoTProyecto.git
```

```powershell
cd IoTProyecto
```

### 2. Credenciales de AWS

- **Cuenta propia:** configura `aws configure` o las variables `AWS_ACCESS_KEY_ID` y `AWS_SECRET_ACCESS_KEY`. El usuario necesita permisos sobre IoT, Lambda, IAM, DynamoDB, API Gateway, Secrets Manager, CloudWatch y SNS.
- **AWS Academy:** en el laboratorio abre *AWS Details → AWS CLI → Show* y pega el bloque en `%USERPROFILE%\.aws\credentials`. Las credenciales caducan al cerrar la sesión: vuelve a copiarlas.

Nunca guardes credenciales dentro del proyecto.

### 3. Configurar Terraform

```powershell
Copy-Item 1_AWS/infra/terraform.tfvars.example 1_AWS/infra/terraform.tfvars
```

Edita `terraform.tfvars`. En AWS Academy deja `rol_existente = "LabRole"`. En una cuenta propia déjalo vacío.

### 4. Desplegar la nube

```powershell
terraform -chdir=1_AWS/infra init
```

```powershell
terraform -chdir=1_AWS/infra plan "-out=plan.tfplan"
```

```powershell
terraform -chdir=1_AWS/infra apply plan.tfplan
```

Al terminar, Terraform muestra `endpoint_iot` y `url_monitoreo`, y deja los certificados de cada placa en `1_AWS/infra/certs/cam/` y `1_AWS/infra/certs/ctrl/`.

### 5. Guardar la API key de Gemini

Consola de AWS → **Secrets Manager** → `semaforo-iot/gemini-api-key` → *Retrieve secret value* → *Set secret value* → texto plano con **solo** la clave.

### 6. Descargar Amazon Root CA 1

Guarda <https://www.amazontrust.com/repository/AmazonRootCA1.pem> como `1_AWS/infra/certs/AmazonRootCA1.pem`.

### 7. Probar sin hardware (opcional)

```powershell
pip install -r 5_SIMULADOR/requirements.txt
```

```powershell
python 5_SIMULADOR/simulador.py (terraform -chdir=1_AWS/infra output -raw endpoint_iot) foto.jpg
```

`foto.jpg` es cualquier foto de un semáforo. Abre la URL de `url_monitoreo` para ver el resultado.

### 8. Firmware de la ESP32-CAM

1. Copia `2_ESP32CAM/camara_aws/secrets.h.example` como `secrets.h` en la misma carpeta.
2. Completa WiFi (2.4 GHz), `AWS_ENDPOINT` y pega Root CA, certificado y llave de `certs/cam/`.
3. Abre `camara_aws.ino` en Arduino IDE con esta configuración:

| Opción | Valor |
|---|---|
| Placa | AI Thinker ESP32-CAM |
| PSRAM | Enabled |
| Partition Scheme | Huge APP (3MB No OTA/1MB SPIFFS) |
| CPU / Flash | 240 MHz / 80 MHz, DIO |
| Monitor serie | 115200 baudios |

4. Sube el código. Publica una foto QVGA cada 10 s (`INTERVALO_MS`).

### 9. Firmware del ESP32 controlador

1. Copia `3_ESP32CONTROLADOR/controlador_aws/secrets.h.example` como `secrets.h`.
2. Completa WiFi, `AWS_ENDPOINT` y los certificados de `certs/ctrl/` (no los de la cámara).
3. Placa: *ESP32 Dev Module*. Sube `controlador_aws.ino`.

Pines por defecto (se cambian al inicio del `.ino`):

| Componente | Pin |
|---|---|
| HC-SR04 TRIG / ECHO | 5 / 18 (ECHO a 3.3 V con divisor o TXS0108E) |
| PIR | 26 |
| FC-37 A0 / D0 | 34 / 27 |
| Servo | 13 |
| Buzzer | 23 |

Reglas principales del controlador:

| Parámetro | Valor |
|---|---|
| Rango máximo de objetos (`DIST_MAX_SALIDA`) | **60 cm** |
| Muy cerca / Cerca / Despejado | < 20 cm / 20–39 cm / ≥ 40 cm o sin objeto |
| Lluvia: llovizna / moderada / fuerte | 10 % / 40 % / 70 % |
| Confianza mínima del semáforo | 0.7 |
| Prioridad de sonidos | semáforo > peatón (PIR) > lluvia |

### 10. Verificar

1. Consola AWS → *IoT Core → MQTT test client* → suscríbete a `semaforo/#`.
2. Deben llegar la foto, los sensores y el resultado.
3. La página `url_monitoreo` muestra la foto, el color y la telemetría.
4. Si algo falla, revisa los logs de CloudWatch `/aws/lambda/analisis-semaforo` y `/aws/iot/semaforo-iot/errores-reglas`.

| Síntoma | Causa probable |
|---|---|
| `mqtt.state()` = -2 | Certificados mal pegados, de la otra placa, o red que bloquea el puerto 8883 |
| Conecta y se desconecta | Client ID distinto o topic no permitido por la política |
| Siempre `DESCONOCIDO` | API key de Gemini no guardada o inválida |

### 11. Dashboard estático (opcional)

`4_DASHBOARD/index.html` funciona sin AWS en modo `demo`. Para usar datos reales, cambia en el bloque `CONFIG` `MODO: 'aws'` y `API_URL` por tu URL de API Gateway. No subas la URL real si el dashboard no tiene autenticación.

### 12. Borrar todo al terminar

```powershell
terraform -chdir=1_AWS/infra destroy
```

## Seguridad

- `secrets.h`, `terraform.tfvars`, `*.tfstate`, `*.tfplan` y `1_AWS/infra/certs/` contienen datos sensibles y están en `.gitignore`.
- `terraform.tfstate` guarda las llaves privadas en texto plano. No lo compartas.
- No pegues llaves privadas en chats ni herramientas de IA.
- Si una llave se filtró, ejecuta `terraform -chdir=1_AWS/infra apply -replace=...` sobre el certificado afectado o destruye y vuelve a desplegar.
- Alarma de costo opcional: `correo_alerta` en `terraform.tfvars`.

## Documentación

- [6_DOCUMENTACION/EXPLICACION.md](6_DOCUMENTACION/EXPLICACION.md): cómo funciona la parte de AWS en detalle.
- [6_DOCUMENTACION/GUIA_ARDUINO.md](6_DOCUMENTACION/GUIA_ARDUINO.md): contrato de datos y guía de firmware.
- [6_DOCUMENTACION/CONTEXTO.md](6_DOCUMENTACION/CONTEXTO.md): requisitos del firmware de la ESP32-CAM.
