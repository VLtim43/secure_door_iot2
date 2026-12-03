locals {
  card_read_zip = "${path.module}/../backend/build/card_read.zip"
}

resource "aws_iam_role" "card_read_lambda" {
  name = "${var.thing_name}-card-read-lambda"

  assume_role_policy = jsonencode({
    Version = "2012-10-17"
    Statement = [{
      Effect    = "Allow"
      Action    = "sts:AssumeRole"
      Principal = { Service = "lambda.amazonaws.com" }
    }]
  })
}

resource "aws_iam_role_policy_attachment" "card_read_logs" {
  role       = aws_iam_role.card_read_lambda.name
  policy_arn = "arn:aws:iam::aws:policy/service-role/AWSLambdaBasicExecutionRole"
}

resource "aws_iam_role_policy" "card_read_publish" {
  name = "publish-card-decision"
  role = aws_iam_role.card_read_lambda.id

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [{
      Effect   = "Allow"
      Action   = "iot:Publish"
      Resource = "arn:aws:iot:${data.aws_region.current.name}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/decision"
    }]
  })
}

resource "aws_iam_role_policy" "qr_publish" {
  name = "publish-qr-code"
  role = aws_iam_role.card_read_lambda.id

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [{
      Effect   = "Allow"
      Action   = "iot:Publish"
      Resource = "arn:aws:iot:${data.aws_region.current.name}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/qr/show"
    }]
  })
}

resource "aws_dynamodb_table" "totp_secrets" {
  name         = "${var.thing_name}-totp-secrets"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "thing_name"

  attribute {
    name = "thing_name"
    type = "S"
  }
}

resource "aws_iam_role_policy" "totp_secrets_write" {
  name = "write-totp-secret"
  role = aws_iam_role.card_read_lambda.id

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [{
      Effect   = "Allow"
      Action   = "dynamodb:PutItem"
      Resource = aws_dynamodb_table.totp_secrets.arn
    }]
  })
}

resource "aws_lambda_function" "card_read" {
  function_name    = "${var.thing_name}-card-read"
  role             = aws_iam_role.card_read_lambda.arn
  filename         = local.card_read_zip
  source_code_hash = fileexists(local.card_read_zip) ? filebase64sha256(local.card_read_zip) : null
  handler          = "bootstrap"
  runtime          = "provided.al2023"
  architectures    = ["arm64"]
  timeout          = 10

  environment {
    variables = {
      IOT_ENDPOINT       = data.aws_iot_endpoint.mqtt.endpoint_address
      THING_NAME         = var.thing_name
      TOTP_SECRETS_TABLE = aws_dynamodb_table.totp_secrets.name
    }
  }

  depends_on = [
    aws_iam_role_policy_attachment.card_read_logs,
    aws_iam_role_policy.card_read_publish,
    aws_iam_role_policy.qr_publish,
    aws_iam_role_policy.totp_secrets_write,
  ]
}

resource "aws_iot_topic_rule" "card_read" {
  name        = "door_card_read"
  enabled     = true
  sql         = "SELECT *, topic(2) AS thing_name FROM 'doors/${var.thing_name}/card-read'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "from_iot" {
  statement_id   = "AllowIoTCardRead"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.card_read.arn
  source_account = data.aws_caller_identity.current.account_id
}

# Public test endpoint only. Replace with authenticated access before production.
resource "aws_lambda_function_url" "qr_test" {
  function_name      = aws_lambda_function.card_read.function_name
  authorization_type = "NONE"

  cors {
    allow_origins = ["*"]
    allow_methods = ["POST"]
    allow_headers = ["content-type"]
    max_age       = 300
  }
}

resource "aws_lambda_permission" "qr_test_url" {
  statement_id           = "AllowPublicQRTestURL"
  action                 = "lambda:InvokeFunctionUrl"
  function_name          = aws_lambda_function.card_read.function_name
  principal              = "*"
  function_url_auth_type = "NONE"
}

# AWS also requires InvokeFunction for new public URLs. Provider v5 cannot
# restrict this permission to URL invocations; remove both test permissions
# when replacing the endpoint with authenticated access.
resource "aws_lambda_permission" "qr_test_invoke" {
  statement_id  = "AllowPublicQRTestInvoke"
  action        = "lambda:InvokeFunction"
  function_name = aws_lambda_function.card_read.function_name
  principal     = "*"
}

output "qr_test_url" {
  value = aws_lambda_function_url.qr_test.function_url
}
