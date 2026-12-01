locals {
  topic_base = "semaforo/${var.dispositivo_id}"

  # Permisos mínimos de cada placa.
  dispositivos = {
    cam = {
      publica  = "${local.topic_base}/foto"
      suscribe = []
    }
    ctrl = {
      publica  = "${local.topic_base}/sensores"
      suscribe = ["${local.topic_base}/resultado"]
    }
  }
}

resource "aws_iot_thing" "placa" {
  for_each = local.dispositivos
  name     = "${var.dispositivo_id}-${each.key}"
}

resource "aws_iot_certificate" "placa" {
  for_each = local.dispositivos
  active   = true
}

resource "aws_iot_policy" "placa" {
  for_each = local.dispositivos
  name     = "${var.proyecto}-${each.key}"

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = concat(
      [
        {
          Effect   = "Allow"
          Action   = "iot:Connect"
          Resource = "${local.arn_iot}:client/${aws_iot_thing.placa[each.key].name}"
        },
        {
          Effect   = "Allow"
          Action   = "iot:Publish"
          Resource = "${local.arn_iot}:topic/${each.value.publica}"
        },
      ],
      [for t in each.value.suscribe : {
        Effect   = "Allow"
        Action   = "iot:Subscribe"
        Resource = "${local.arn_iot}:topicfilter/${t}"
      }],
      [for t in each.value.suscribe : {
        Effect   = "Allow"
        Action   = "iot:Receive"
        Resource = "${local.arn_iot}:topic/${t}"
      }],
    )
  })
}

resource "aws_iot_policy_attachment" "placa" {
  for_each = local.dispositivos
  policy   = aws_iot_policy.placa[each.key].name
  target   = aws_iot_certificate.placa[each.key].arn
}

resource "aws_iot_thing_principal_attachment" "placa" {
  for_each  = local.dispositivos
  thing     = aws_iot_thing.placa[each.key].name
  principal = aws_iot_certificate.placa[each.key].arn
}

resource "local_sensitive_file" "certificado" {
  for_each = local.dispositivos
  filename = "${path.module}/certs/${each.key}/certificado.pem.crt"
  content  = aws_iot_certificate.placa[each.key].certificate_pem
}

resource "local_sensitive_file" "llave" {
  for_each = local.dispositivos
  filename = "${path.module}/certs/${each.key}/privada.pem.key"
  content  = aws_iot_certificate.placa[each.key].private_key
}

# --- Reglas ---

data "aws_iam_policy_document" "asumir_iot" {
  statement {
    actions = ["sts:AssumeRole"]
    principals {
      type        = "Service"
      identifiers = ["iot.amazonaws.com"]
    }
  }
}

resource "aws_cloudwatch_log_group" "reglas" {
  name              = "/aws/iot/${var.proyecto}/errores-reglas"
  retention_in_days = 7
}

resource "aws_iam_role" "reglas" {
  count              = local.crear_roles ? 1 : 0
  name               = "${var.proyecto}-reglas-iot"
  assume_role_policy = data.aws_iam_policy_document.asumir_iot.json
}

resource "aws_iam_role_policy" "reglas" {
  count = local.crear_roles ? 1 : 0
  name  = "permisos"
  role  = aws_iam_role.reglas[0].id
  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [
      {
        Effect   = "Allow"
        Action   = "dynamodb:PutItem"
        Resource = aws_dynamodb_table.lecturas.arn
      },
      {
        Effect   = "Allow"
        Action   = ["logs:CreateLogStream", "logs:DescribeLogStreams", "logs:PutLogEvents"]
        Resource = "${aws_cloudwatch_log_group.reglas.arn}:*"
      },
    ]
  })
}

resource "aws_iot_topic_rule" "foto" {
  name        = "regla_foto"
  enabled     = true
  sql_version = "2016-03-23"
  sql         = "SELECT encode(*, 'base64') AS imagen, topic(2) AS id FROM 'semaforo/+/foto'"

  lambda {
    function_arn = aws_lambda_function.analisis.arn
  }

  error_action {
    cloudwatch_logs {
      log_group_name = aws_cloudwatch_log_group.reglas.name
      role_arn       = local.rol_reglas
    }
  }
}

resource "aws_lambda_permission" "iot" {
  statement_id  = "PermitirReglaFoto"
  action        = "lambda:InvokeFunction"
  function_name = aws_lambda_function.analisis.function_name
  principal     = "iot.amazonaws.com"
  source_arn    = aws_iot_topic_rule.foto.arn
}

resource "aws_iot_topic_rule" "sensores" {
  name        = "regla_sensores"
  enabled     = true
  sql_version = "2016-03-23"
  sql         = "SELECT *, topic(2) AS id, timestamp() AS ts, floor(timestamp() / 1000) + 86400 AS ttl FROM 'semaforo/+/sensores'"

  dynamodbv2 {
    role_arn = local.rol_reglas
    put_item {
      table_name = aws_dynamodb_table.lecturas.name
    }
  }

  error_action {
    cloudwatch_logs {
      log_group_name = aws_cloudwatch_log_group.reglas.name
      role_arn       = local.rol_reglas
    }
  }
}
