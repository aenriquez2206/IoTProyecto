"""monitoreo-web: HTML en / y datos en /datos (solo lectura de DynamoDB)."""
import json
import os
import time
from decimal import Decimal
from pathlib import Path

import boto3
from boto3.dynamodb.conditions import Key

tabla = boto3.resource("dynamodb").Table(os.environ["TABLA"])
DISPOSITIVO = os.environ["DISPOSITIVO"]
PAGINA = (Path(__file__).parent / "index.html").read_text(encoding="utf-8")
HISTORIAL = 60  # lecturas que se envían para los gráficos


def numero(valor):
    if isinstance(valor, Decimal):
        return int(valor) if valor == valor.to_integral_value() else float(valor)
    raise TypeError(type(valor).__name__)


def responder(tipo, cuerpo, estado=200):
    return {
        "statusCode": estado,
        "headers": {"Content-Type": f"{tipo}; charset=utf-8", "Cache-Control": "no-store"},
        "body": cuerpo,
    }


def datos():
    lecturas = tabla.query(
        KeyConditionExpression=Key("id").eq(DISPOSITIVO),
        ScanIndexForward=False,
        Limit=HISTORIAL,
    )["Items"]
    foto = tabla.get_item(Key={"id": f"{DISPOSITIVO}#foto", "ts": 0}).get("Item")
    return {
        "ahora": int(time.time() * 1000),
        "sensores": lecturas[0] if lecturas else None,
        "foto": foto,
        "historial": lecturas[::-1],  # de la más antigua a la más reciente
    }


def lambda_handler(event, context):
    ruta = event.get("rawPath", "/")
    if ruta == "/":
        return responder("text/html", PAGINA)
    if ruta == "/datos":
        return responder("application/json", json.dumps(datos(), default=numero))
    return responder("text/plain", "No encontrado", 404)
