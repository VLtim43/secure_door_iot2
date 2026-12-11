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
      Effect = "Allow"
      Action = "iot:Publish"
      Resource = [
        "arn:aws:iot:${data.aws_region.current.region}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/decision",
        "arn:aws:iot:${data.aws_region.current.region}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/sync-status",
        "arn:aws:iot:${data.aws_region.current.region}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/totp-setup",
        "arn:aws:iot:${data.aws_region.current.region}:${data.aws_caller_identity.current.account_id}:topic/doors/${var.thing_name}/card-cache",
      ]
    }]
  })
}

resource "aws_iam_role_policy" "card_read_lookup" {
  name = "lookup-allowed-cards"
  role = aws_iam_role.card_read_lambda.id

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [{
      Effect   = "Allow"
      Action   = ["dynamodb:GetItem", "dynamodb:Scan"]
      Resource = aws_dynamodb_table.allowed_cards.arn
    }]
  })
}

resource "aws_iam_role_policy" "door_sync" {
  name = "manage-door-sync"
  role = aws_iam_role.card_read_lambda.id

  policy = jsonencode({
    Version = "2012-10-17"
    Statement = [
      {
        Effect   = "Allow"
        Action   = ["dynamodb:PutItem", "dynamodb:UpdateItem", "dynamodb:DeleteItem"]
        Resource = aws_dynamodb_table.door_sync.arn
      },
      {
        Effect   = "Allow"
        Action   = ["dynamodb:PutItem", "dynamodb:GetItem", "dynamodb:UpdateItem", "dynamodb:DeleteItem"]
        Resource = aws_dynamodb_table.owners.arn
      },
      {
        Effect   = "Allow"
        Action   = ["dynamodb:PutItem", "dynamodb:GetItem", "dynamodb:UpdateItem", "dynamodb:Query"]
        Resource = aws_dynamodb_table.access_attempts.arn
      },
    ]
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
      IOT_ENDPOINT   = data.aws_iot_endpoint.mqtt.endpoint_address
      THING_NAME     = var.thing_name
      CARDS_TABLE    = aws_dynamodb_table.allowed_cards.name
      SYNC_TABLE     = aws_dynamodb_table.door_sync.name
      OWNERS_TABLE   = aws_dynamodb_table.owners.name
      ATTEMPTS_TABLE = aws_dynamodb_table.access_attempts.name
    }
  }

  depends_on = [
    aws_iam_role_policy_attachment.card_read_logs,
    aws_iam_role_policy.card_read_publish,
    aws_iam_role_policy.card_read_lookup,
    aws_iam_role_policy.door_sync,
  ]
}

resource "aws_iot_topic_rule" "card_read" {
  name        = "door_card_read"
  enabled     = true
  sql         = "SELECT uid, request_id, topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/card-read'"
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

resource "aws_iot_topic_rule" "door_sync" {
  name        = "door_sync"
  enabled     = true
  sql         = "SELECT action, code, issued_at, expires_at, topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/sync'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "sync_from_iot" {
  statement_id   = "AllowIoTDoorSync"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.door_sync.arn
  source_account = data.aws_caller_identity.current.account_id
}

resource "aws_iot_topic_rule" "access_response" {
  name        = "door_access_response"
  enabled     = true
  sql         = "SELECT request_id, step, method, code, action, topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/access-response'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "access_response_from_iot" {
  statement_id   = "AllowIoTAccessResponse"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.access_response.arn
  source_account = data.aws_caller_identity.current.account_id
}

resource "aws_iot_topic_rule" "totp_confirm" {
  name        = "door_totp_confirm"
  enabled     = true
  sql         = "SELECT code, topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/totp-confirm'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "totp_confirm_from_iot" {
  statement_id   = "AllowIoTTOTPConfirm"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.totp_confirm.arn
  source_account = data.aws_caller_identity.current.account_id
}

resource "aws_iot_topic_rule" "card_cache_request" {
  name        = "door_card_cache_request"
  enabled     = true
  sql         = "SELECT topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/card-cache-request'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "card_cache_request_from_iot" {
  statement_id   = "AllowIoTCardCacheRequest"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.card_cache_request.arn
  source_account = data.aws_caller_identity.current.account_id
}

resource "aws_iot_topic_rule" "servo_opening" {
  name        = "door_servo_opening"
  enabled     = true
  sql         = "SELECT request_id, opening_commanded_at, topic(2) AS thing_name, topic(3) AS mqtt_route, 'mqtt-iot' AS event_type FROM 'doors/${var.thing_name}/servo-opening'"
  sql_version = "2016-03-23"

  lambda {
    function_arn = aws_lambda_function.card_read.arn
  }
}

resource "aws_lambda_permission" "servo_opening_from_iot" {
  statement_id   = "AllowIoTServoOpening"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "iot.amazonaws.com"
  source_arn     = aws_iot_topic_rule.servo_opening.arn
  source_account = data.aws_caller_identity.current.account_id
}

resource "aws_lambda_function_url" "pairing" {
  function_name      = aws_lambda_function.card_read.function_name
  authorization_type = "NONE"

  cors {
    allow_origins = ["*"]
    allow_methods = ["POST"]
    allow_headers = ["content-type"]
  }
}

resource "aws_lambda_permission" "pairing_url_public" {
  statement_id           = "AllowPublicPairingURL"
  action                 = "lambda:InvokeFunctionUrl"
  function_name          = aws_lambda_function.card_read.function_name
  principal              = "*"
  function_url_auth_type = "NONE"

  depends_on = [aws_lambda_function_url.pairing]
}

resource "aws_lambda_permission" "pairing_url_invoke" {
  statement_id             = "AllowPublicPairingURLInvoke"
  action                   = "lambda:InvokeFunction"
  function_name            = aws_lambda_function.card_read.function_name
  principal                = "*"
  invoked_via_function_url = true

  depends_on = [aws_lambda_function_url.pairing]
}

output "pairing_url" {
  value = aws_lambda_function_url.pairing.function_url
}
