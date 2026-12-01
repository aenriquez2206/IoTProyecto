variable "region" {
  type    = string
  default = "us-east-1"
}

variable "proyecto" {
  type    = string
  default = "semaforo-iot"
}

variable "dispositivo_id" {
  description = "El {id} de los topics semaforo/{id}/..."
  type        = string
  default     = "semaforo01"

  validation {
    condition     = can(regex("^[a-zA-Z0-9_-]+$", var.dispositivo_id))
    error_message = "Solo letras, números, guion y guion bajo."
  }
}

variable "modelo_gemini" {
  type    = string
  default = "gemini-3.5-flash-lite"
}

variable "umbral_confianza" {
  description = "Por debajo de este valor la luz se reporta como DESCONOCIDO. Valor provisional."
  type        = number
  default     = 0.7
}

variable "correo_alerta" {
  description = "Correo para la alarma de costo. Vacío = no se crea."
  type        = string
  default     = ""
}

variable "limite_costo_usd" {
  type    = number
  default = 5
}

variable "rol_existente" {
  description = "Rol IAM ya creado para las Lambdas y las reglas IoT (AWS Academy: LabRole). Vacío = Terraform crea los roles."
  type        = string
  default     = ""
}
