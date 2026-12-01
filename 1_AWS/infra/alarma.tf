# Requiere activar "Receive CloudWatch billing alerts" en Billing preferences
# y confirmar la suscripción que llega al correo.
resource "aws_sns_topic" "costo" {
  count    = var.correo_alerta == "" ? 0 : 1
  provider = aws.facturacion
  name     = "${var.proyecto}-costo"
}

resource "aws_sns_topic_subscription" "costo" {
  count     = var.correo_alerta == "" ? 0 : 1
  provider  = aws.facturacion
  topic_arn = aws_sns_topic.costo[0].arn
  protocol  = "email"
  endpoint  = var.correo_alerta
}

resource "aws_cloudwatch_metric_alarm" "costo" {
  count               = var.correo_alerta == "" ? 0 : 1
  provider            = aws.facturacion
  alarm_name          = "${var.proyecto}-costo"
  namespace           = "AWS/Billing"
  metric_name         = "EstimatedCharges"
  dimensions          = { Currency = "USD" }
  statistic           = "Maximum"
  period              = 21600
  evaluation_periods  = 1
  threshold           = var.limite_costo_usd
  comparison_operator = "GreaterThanThreshold"
  alarm_actions       = [aws_sns_topic.costo[0].arn]
}
