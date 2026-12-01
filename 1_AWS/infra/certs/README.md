# certs/ (generada, no se sube)

Terraform escribe aquí los certificados de cada placa al hacer `apply`:

```
certs/
├── AmazonRootCA1.pem          (descargar a mano, ver README raíz)
├── cam/certificado.pem.crt    ESP32-CAM
├── cam/privada.pem.key        ESP32-CAM  ← llave privada
├── ctrl/certificado.pem.crt   ESP32 controlador
└── ctrl/privada.pem.key       ESP32 controlador  ← llave privada
```

Todo lo de esta carpeta (salvo este README) está en `.gitignore`.
