# Explicación del repositorio: parte AWS del semáforo IoT

## 1. Qué es

La nube de un asistente para que una persona ciega sepa cuándo cruzar. Una **ESP32-CAM** envía fotos del semáforo y un **ESP32 controlador** envía datos de sus sensores. AWS analiza las fotos con **Google Gemini**, devuelve el color de la luz y muestra todo en una página de monitoreo.

Es una **demo**: no reemplaza bastón ni guía, y el monitoreo web no tiene autenticación.

Todo es *serverless* (sin servidores que administrar) y se crea con **Terraform** en `us-east-1`.

## 2. Estructura de carpetas

```
IoTProyecto/
├── 1_AWS/
│   ├── infra/              Terraform (main, variables, iot, lambda, datos, api, alarma, outputs)
│   │   ├── terraform.tfvars.example   Copiar a terraform.tfvars (usa LabRole en AWS Academy)
│   │   ├── certs/          (generada) certificados y llaves de las placas
│   │   └── build/          (generada) ZIP de las Lambdas
│   └── lambdas/
│       ├── analisis_semaforo/handler.py   Analiza la foto
│       └── monitoreo_web/                 handler.py e index.html
├── 2_ESP32CAM/             Firmware de la cámara
├── 3_ESP32CONTROLADOR/     Firmware del controlador (sensores y actuadores)
├── 4_DASHBOARD/            Dashboard estático alternativo y propuestas
├── 5_SIMULADOR/simulador.py  Imita las dos placas para probar sin hardware
├── 6_DOCUMENTACION/        Este documento, guías y diagrama de arquitectura
└── README.md               Pasos para desplegar, probar y borrar
```

## 3. Cómo viajan los datos

### A. Foto del semáforo

```
ESP32-CAM --foto JPEG--> IoT Core --regla_foto--> Lambda analisis-semaforo
                                                   |-- lee la API key (Secrets Manager)
                                                   |-- consulta a Gemini
ESP32 controlador <--resultado-- IoT Core <--------|
                                                   '-- guarda la última foto (DynamoDB)
```

### B. Telemetría de sensores

```
ESP32 controlador --JSON--> IoT Core --regla_sensores--> DynamoDB (se borra a las 24 h)
```

### C. Monitoreo web

```
Navegador --HTTPS--> API Gateway --> Lambda monitoreo-web --lee--> DynamoDB
```

## 4. Los servicios y para qué sirven

| Servicio | Nombre en el proyecto | Función |
|---|---|---|
| IoT Core | `semaforo01-cam`, `semaforo01-ctrl` | Recibe y entrega mensajes MQTT de las placas |
| IoT Rules | `regla_foto`, `regla_sensores` | Deciden adónde va cada mensaje |
| Lambda | `analisis-semaforo` | Analiza la foto (Python 3.13, ARM64, 256 MB) |
| Lambda | `monitoreo-web` | Entrega la página y los datos |
| DynamoDB | `semaforo-iot-lecturas` | Guarda lecturas y la última foto |
| Secrets Manager | `semaforo-iot/gemini-api-key` | Guarda la API key de Gemini |
| API Gateway | `semaforo-iot-monitoreo` | URL pública HTTPS |
| CloudWatch | grupos de logs (7 días) y alarma de costo | Registra ejecuciones y errores de reglas |
| SNS | `semaforo-iot-costo` (opcional) | Envía la alarma de costo por correo |

## 5. Piezas en detalle

### IoT Core (`iot.tf`)

Cada placa tiene su *thing*, su certificado X.509 y una política con lo mínimo:

| Placa | Publica en | Se suscribe a |
|---|---|---|
| Cámara | `semaforo/semaforo01/foto` | nada |
| Controlador | `semaforo/semaforo01/sensores` | `semaforo/semaforo01/resultado` |

Reglas:

- **`regla_foto`** convierte el JPEG a base64, saca el id del topic e invoca la Lambda.
- **`regla_sensores`** añade `id`, `ts` (hora) y `ttl` (vencimiento) y escribe directo en DynamoDB.
- Si una acción falla, se anota en `/aws/iot/semaforo-iot/errores-reglas`.

### Lambda `analisis-semaforo`

1. Descarta la foto si no es JPEG o pesa más de 100 KB.
2. Pide a Gemini (`gemini-3.5-flash-lite`) el color y la confianza.
3. Responde `DESCONOCIDO` si Gemini falla, contesta mal o la confianza es menor a 0.7.
4. Publica `{"luz", "confianza", "ts"}` y guarda la foto.

No reintenta y descarta eventos de más de 60 s, porque una foto vieja no sirve para cruzar. El controlador, además, ignora resultados con más de 8 s según `ts` (ver [GUIA_ARDUINO.md](GUIA_ARDUINO.md)).

### Lambda `monitoreo-web`

- `GET /` devuelve la página (`index.html`).
- `GET /datos` devuelve la última lectura y la última foto.
- La página consulta cada 3 s. Marca "Sin conexión" tras 30 s sin sensores o 150 s sin foto.

### DynamoDB (`datos.tf`)

| Elemento | `id` (clave de partición) | `ts` (clave de orden) |
|---|---|---|
| Lectura de sensores | `semaforo01` | hora en milisegundos |
| Última foto | `semaforo01#foto` | `0` (siempre se sobrescribe) |

### Permisos

En una cuenta propia, Terraform crea un rol mínimo para cada Lambda y otro para las reglas. En **AWS Academy** no se pueden crear roles, así que `terraform.tfvars` (copiado de `terraform.tfvars.example`) indica usar `LabRole`, que tiene permisos más amplios.

## 6. Parámetros que se pueden cambiar (`variables.tf`)

| Variable | Valor por defecto | Para qué |
|---|---|---|
| `region` | `us-east-1` | Región de AWS |
| `proyecto` | `semaforo-iot` | Prefijo de nombres |
| `dispositivo_id` | `semaforo01` | El `{id}` de los topics |
| `modelo_gemini` | `gemini-3.5-flash-lite` | Modelo que analiza la foto |
| `umbral_confianza` | `0.7` | Confianza mínima (provisional) |
| `correo_alerta` | vacío | Activa la alarma de costo |
| `limite_costo_usd` | `5` | Umbral de esa alarma |
| `rol_existente` | vacío (`LabRole` en `terraform.tfvars.example`) | Reutilizar un rol IAM |

## 7. Uso básico

Los pasos completos están en el [README](../README.md). Desde la raíz del repositorio:

```powershell
Copy-Item 1_AWS/infra/terraform.tfvars.example 1_AWS/infra/terraform.tfvars
```

```powershell
terraform -chdir=1_AWS/infra init
```

```powershell
terraform -chdir=1_AWS/infra plan "-out=plan.tfplan"
```

```powershell
terraform -chdir=1_AWS/infra apply plan.tfplan
```

Después del primer despliegue hay que pegar la API key en Secrets Manager como **texto no cifrado**.

Para borrar todo:

```powershell
terraform -chdir=1_AWS/infra destroy
```

## 8. Seguridad y cuidados

- La URL de monitoreo es **pública**: cualquiera que la tenga ve fotos y lecturas. Solo limita las peticiones (5 por segundo, ráfaga de 10).
- **No compartir ni subir** `1_AWS/infra/certs/`, `terraform.tfstate`, `terraform.tfvars`, `plan.tfplan` ni `secrets.h`: contienen o pueden contener secretos. Ya están en `.gitignore`.
- Quien clone el repositorio sin el `terraform.tfstate` no podrá administrar lo ya desplegado.
- Las credenciales del laboratorio caducan; hay que volver a copiarlas.
- En el nivel gratuito, Google puede usar las fotos enviadas a Gemini; evitar personas y placas.

## 9. Estado actual (30 de noviembre de 2026)

| Elemento | Estado |
|---|---|
| Recursos de AWS | Desplegados |
| Página y `/datos` | Respondían al comprobarlos tras el despliegue |
| Lógica de las Lambdas | Probada en local con AWS y Gemini simulados |
| Firmware ESP32-CAM | Escrito (`2_ESP32CAM/`) |
| Firmware ESP32 controlador | Escrito con correcciones, sin compilar ni probar en la placa (`3_ESP32CONTROLADOR/`) |
| Flujo de sensores y de foto con hardware real | Sin comprobar |

**Pendiente de decidir:** cómo sabe la cámara que hay actividad para alternar entre 5 s y 60 s. Por ahora envía una foto cada 10 s.
