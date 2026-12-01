"""Hace de ESP32 y ESP32-CAM para probar AWS sin hardware.

Requiere: pip install paho-mqtt  y  1_AWS/infra/certs/AmazonRootCA1.pem (ver README).
Uso: python scripts/simulador.py ENDPOINT_IOT foto.jpg [dispositivo_id]
"""
import json
import ssl
import sys
import time
from pathlib import Path

import paho.mqtt.client as mqtt

CERTS = Path(__file__).resolve().parent.parent / "1_AWS" / "infra" / "certs"


def conectar(endpoint, client_id, placa, al_conectar=None, al_recibir=None):
    cliente = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=client_id)
    cliente.tls_set(
        ca_certs=str(CERTS / "AmazonRootCA1.pem"),
        certfile=str(CERTS / placa / "certificado.pem.crt"),
        keyfile=str(CERTS / placa / "privada.pem.key"),
        tls_version=ssl.PROTOCOL_TLS_CLIENT,
    )
    if al_conectar:
        cliente.on_connect = al_conectar
    if al_recibir:
        cliente.on_message = al_recibir
    cliente.connect(endpoint, 8883)
    cliente.loop_start()
    limite = time.time() + 10
    while not cliente.is_connected():
        if time.time() > limite:
            sys.exit(f"No se pudo conectar como {client_id}")
        time.sleep(0.1)
    return cliente


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    endpoint, foto = sys.argv[1], Path(sys.argv[2]).read_bytes()
    dispositivo = sys.argv[3] if len(sys.argv) > 3 else "semaforo01"
    base = f"semaforo/{dispositivo}"

    ctrl = conectar(
        endpoint, f"{dispositivo}-ctrl", "ctrl",
        al_conectar=lambda c, *_: c.subscribe(f"{base}/resultado", qos=1),
        al_recibir=lambda c, u, m: print("Resultado:", m.payload.decode()),
    )
    cam = conectar(endpoint, f"{dispositivo}-cam", "cam")
    time.sleep(1)

    lectura = {
        "distancia_cm": 80,
        "objeto_detectado": True,
        "movimiento_detectado": True,
        "lluvia_detectada": False,
        "valor_analogico": 4000,
        "lluvia_pct": 3,
    }
    ctrl.publish(f"{base}/sensores", json.dumps(lectura), qos=1).wait_for_publish(5)
    cam.publish(f"{base}/foto", foto, qos=1).wait_for_publish(5)
    print("Publicado. Esperando resultado 15 s...")
    time.sleep(15)

    for cliente in (cam, ctrl):
        cliente.disconnect()
        cliente.loop_stop()


if __name__ == "__main__":
    main()
