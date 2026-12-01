locals {
  funciones = {
    analisis  = { nombre = "analisis-semaforo", carpeta = "analisis_semaforo" }
    monitoreo = { nombre = "monitoreo-web", carpeta = "monitoreo_web" }
  }
}

data "archive_file" "codigo" {
  for_each    = local.funciones
  type        = "zip"
  source_dir  = "${path.module}/../lambdas/${each.value.carpeta}"
  output_path = "${path.module}/build/${each.value.nombre}.zip"
  excludes    = ["__pycache__"]
}

data "aws_iam_policy_document" "asumir_lambda" {
  statement {
    actions = ["sts:AssumeRole"]
    principals {
      type        = "Service"
      identifiers = ["lambda.amazonaws.com"]
    }
  }
}

resource "aws_cloudwatch_log_group" "lambda" {
  for_each          = local.funciones
  name              = "/aws/lambda/${each.value.nombre}"
  retention_in_days = 7
}

# En cuentas de laboratorio no se pueden crear roles: se reutiliza var.rol_existente.
locals {
  crear_roles  = var.rol_existente == ""
  arn_rol_fijo = "arn:aws:iam::${data.aws_caller_identity.actual.account_id}:role/${var.rol_existente}"
  rol_lambda   = { for k, v in local.funciones : k => local.crear_roles ? aws_iam_role.lambda[k].arn : local.arn_rol_fijo }
  rol_reglas   = local.crear_roles ? aws_iam_role.reglas[0].arn : local.arn_rol_fijo
}

resource "aws_iam_role" "lambda" {
  for_each           = { for k, v in local.funciones : k => v if var.rol_existente == "" }
  name               = "${var.proyecto}-${each.value.nombre}"
  assume_role_policy = data.aws_iam_policy_document.asumir_lambda.json
}

data "aws_iam_policy_document" "analisis" {
  statement {
    actions   = ["logs:CreateLogStream", "logs:PutLogEvents"]
    resources = ["${aws_cloudwatch_log_group.lambda["analisis"].arn}:*"]
  }
  statement {
    actions   = ["dynamodb:PutItem"]
    resources = [aws_dynamodb_table.lecturas.arn]
  }
  statement {
    actions   = ["secretsmanager:GetSecretValue"]
    resources = [aws_secretsmanager_secret.gemini.arn]
  }
  statement {
    actions   = ["iot:Publish"]
    resources = ["${local.arn_iot}:topic/semaforo/*/resultado"]
  }
}

data "aws_iam_policy_document" "monitoreo" {
  statement {
    actions   = ["logs:CreateLogStream", "logs:PutLogEvents"]
    resources = ["${aws_cloudwatch_log_group.lambda["monitoreo"].arn}:*"]
  }
  statement {
    actions   = ["dynamodb:Query", "dynamodb:GetItem"]
    resources = [aws_dynamodb_table.lecturas.arn]
  }
}

resource "aws_iam_role_policy" "lambda" {
  for_each = aws_iam_role.lambda
  name     = "permisos"
  role     = each.value.id
  policy = {
    analisis  = data.aws_iam_policy_document.analisis.json
    monitoreo = data.aws_iam_policy_document.monitoreo.json
  }[each.key]
}

resource "aws_lambda_function" "analisis" {
  function_name    = local.funciones.analisis.nombre
  role             = local.rol_lambda["analisis"]
  runtime          = "python3.13"
  architectures    = ["arm64"]
  handler          = "handler.lambda_handler"
  filename         = data.archive_file.codigo["analisis"].output_path
  source_code_hash = data.archive_file.codigo["analisis"].output_base64sha256
  memory_size      = 256
  timeout          = 20

  environment {
    variables = {
      TABLA            = aws_dynamodb_table.lecturas.name
      SECRETO_GEMINI   = aws_secretsmanager_secret.gemini.arn
      MODELO_GEMINI    = var.modelo_gemini
      ENDPOINT_IOT     = data.aws_iot_endpoint.datos.endpoint_address
      UMBRAL_CONFIANZA = tostring(var.umbral_confianza)
    }
  }

  depends_on = [aws_cloudwatch_log_group.lambda, aws_iam_role_policy.lambda]
}

# Una foto vieja no sirve para cruzar: sin reintentos y se descarta tras 60 s.
resource "aws_lambda_function_event_invoke_config" "analisis" {
  function_name                = aws_lambda_function.analisis.function_name
  maximum_retry_attempts       = 0
  maximum_event_age_in_seconds = 60
}

resource "aws_lambda_function" "monitoreo" {
  function_name    = local.funciones.monitoreo.nombre
  role             = local.rol_lambda["monitoreo"]
  runtime          = "python3.13"
  architectures    = ["arm64"]
  handler          = "handler.lambda_handler"
  filename         = data.archive_file.codigo["monitoreo"].output_path
  source_code_hash = data.archive_file.codigo["monitoreo"].output_base64sha256
  memory_size      = 256
  timeout          = 10

  environment {
    variables = {
      TABLA       = aws_dynamodb_table.lecturas.name
      DISPOSITIVO = var.dispositivo_id
    }
  }

  depends_on = [aws_cloudwatch_log_group.lambda, aws_iam_role_policy.lambda]
}
