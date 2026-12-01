terraform {
  required_version = ">= 1.9"

  required_providers {
    aws     = { source = "hashicorp/aws", version = "~> 6.0" }
    archive = { source = "hashicorp/archive", version = "~> 2.4" }
    local   = { source = "hashicorp/local", version = "~> 2.5" }
  }
}

provider "aws" {
  region = var.region
  default_tags {
    tags = { Proyecto = var.proyecto }
  }
}

# Las métricas de facturación solo existen en us-east-1.
provider "aws" {
  alias  = "facturacion"
  region = "us-east-1"
  default_tags {
    tags = { Proyecto = var.proyecto }
  }
}

data "aws_caller_identity" "actual" {}

data "aws_iot_endpoint" "datos" {
  endpoint_type = "iot:Data-ATS"
}

locals {
  arn_iot = "arn:aws:iot:${var.region}:${data.aws_caller_identity.actual.account_id}"
}
