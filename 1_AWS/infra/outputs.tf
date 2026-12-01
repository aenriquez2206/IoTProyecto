output "url_monitoreo" {
  value = aws_apigatewayv2_stage.monitoreo.invoke_url
}

output "endpoint_iot" {
  value = data.aws_iot_endpoint.datos.endpoint_address
}

output "client_ids" {
  value = { for k, t in aws_iot_thing.placa : k => t.name }
}

output "secreto_gemini" {
  value = aws_secretsmanager_secret.gemini.name
}
