resource "aws_dynamodb_table" "lecturas" {
  name         = "${var.proyecto}-lecturas"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "id"
  range_key    = "ts"

  attribute {
    name = "id"
    type = "S"
  }

  attribute {
    name = "ts"
    type = "N"
  }

  ttl {
    attribute_name = "ttl"
    enabled        = true
  }
}

# Solo se crea el contenedor. El valor de la API key se pone a mano en la consola
# para que no quede en el código ni en el estado de Terraform.
resource "aws_secretsmanager_secret" "gemini" {
  name                    = "${var.proyecto}/gemini-api-key"
  recovery_window_in_days = 0
}
