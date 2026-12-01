# Demo: sin autenticación. El límite de peticiones acota el costo si la URL se filtra.
resource "aws_apigatewayv2_api" "monitoreo" {
  name          = "${var.proyecto}-monitoreo"
  protocol_type = "HTTP"
}

resource "aws_apigatewayv2_integration" "monitoreo" {
  api_id                 = aws_apigatewayv2_api.monitoreo.id
  integration_type       = "AWS_PROXY"
  integration_uri        = aws_lambda_function.monitoreo.invoke_arn
  payload_format_version = "2.0"
}

resource "aws_apigatewayv2_route" "monitoreo" {
  for_each  = toset(["GET /", "GET /datos"])
  api_id    = aws_apigatewayv2_api.monitoreo.id
  route_key = each.value
  target    = "integrations/${aws_apigatewayv2_integration.monitoreo.id}"
}

resource "aws_apigatewayv2_stage" "monitoreo" {
  api_id      = aws_apigatewayv2_api.monitoreo.id
  name        = "$default"
  auto_deploy = true

  default_route_settings {
    throttling_rate_limit  = 5
    throttling_burst_limit = 10
  }
}

resource "aws_lambda_permission" "api" {
  statement_id  = "PermitirApiGateway"
  action        = "lambda:InvokeFunction"
  function_name = aws_lambda_function.monitoreo.function_name
  principal     = "apigateway.amazonaws.com"
  source_arn    = "${aws_apigatewayv2_api.monitoreo.execution_arn}/*/*"
}
