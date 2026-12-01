"""analisis-semaforo: foto -> Gemini -> resultado por MQTT y última foto en DynamoDB."""
import base64
import json
import os
import time
import urllib.request
from decimal import Decimal

import boto3

TABLA = os.environ["TABLA"]
SECRETO = os.environ["SECRETO_GEMINI"]
MODELO = os.environ["MODELO_GEMINI"]
ENDPOINT_IOT = os.environ["ENDPOINT_IOT"]
UMBRAL = float(os.environ.get("UMBRAL_CONFIANZA", "0.7"))
MAX_BYTES = 100 * 1024
LUCES = {"ROJO", "AMARILLO", "VERDE", "DESCONOCIDO"}

PROMPT = (
    "Identifica la luz encendida del semáforo peatonal de la foto; si no hay uno peatonal, "
    "responde DESCONOCIDO. Responde solo JSON: "
    '{"luz":"ROJO|AMARILLO|VERDE|DESCONOCIDO","confianza":0.0-1.0}'
)

tabla = boto3.resource("dynamodb").Table(TABLA)
secretos = boto3.client("secretsmanager")
iot = boto3.client("iot-data", endpoint_url=f"https://{ENDPOINT_IOT}")
_api_key = None


def api_key():
    global _api_key
    if _api_key is None:
        _api_key = secretos.get_secret_value(SecretId=SECRETO)["SecretString"].strip()
    return _api_key


def consultar_gemini(imagen_b64):
    cuerpo = {
        "contents": [{"parts": [
            {"text": PROMPT},
            {"inline_data": {"mime_type": "image/jpeg", "data": imagen_b64}},
        ]}],
        "generationConfig": {"responseMimeType": "application/json"},
    }
    peticion = urllib.request.Request(
        f"https://generativelanguage.googleapis.com/v1beta/models/{MODELO}:generateContent",
        data=json.dumps(cuerpo).encode(),
        headers={"Content-Type": "application/json", "x-goog-api-key": api_key()},
    )
    with urllib.request.urlopen(peticion, timeout=10) as respuesta:
        datos = json.load(respuesta)
    return json.loads(datos["candidates"][0]["content"]["parts"][0]["text"])


def interpretar(respuesta):
    """Ante cualquier duda devuelve DESCONOCIDO: el dispositivo lo trata como no cruzar."""
    try:
        luz = str(respuesta["luz"]).upper()
        confianza = float(respuesta["confianza"])
    except (KeyError, TypeError, ValueError):
        return "DESCONOCIDO", 0.0
    if not 0.0 <= confianza <= 1.0:
        return "DESCONOCIDO", 0.0
    if luz not in LUCES or confianza < UMBRAL:
        return "DESCONOCIDO", confianza
    return luz, confianza


def lambda_handler(event, context):
    dispositivo = event["id"]
    imagen = event["imagen"]
    recibido = int(time.time() * 1000)

    crudo = base64.b64decode(imagen, validate=True)
    if len(crudo) > MAX_BYTES or not crudo.startswith(b"\xff\xd8"):
        print(f"Foto descartada: {len(crudo)} bytes o no es JPEG")
        return {"ok": False}

    try:
        luz, confianza = interpretar(consultar_gemini(imagen))
    except Exception as error:  # cualquier fallo debe avisar DESCONOCIDO
        print(f"Error al consultar Gemini: {type(error).__name__}: {error}")
        luz, confianza = "DESCONOCIDO", 0.0

    resultado = {"luz": luz, "confianza": round(confianza, 2), "ts": recibido}
    iot.publish(topic=f"semaforo/{dispositivo}/resultado", qos=1, payload=json.dumps(resultado))

    # Una sola fila por dispositivo, sin ttl: siempre es la última foto.
    tabla.put_item(Item={
        "id": f"{dispositivo}#foto",
        "ts": 0,
        "recibido": recibido,
        "imagen": imagen,
        "luz": luz,
        "confianza": Decimal(str(resultado["confianza"])),
    })
    return {"ok": True, **resultado}
