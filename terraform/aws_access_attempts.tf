resource "aws_dynamodb_table" "access_attempts" {
  name         = "${var.thing_name}-access-attempts"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "door"
  range_key    = "request_id"

  attribute {
    name = "door"
    type = "S"
  }

  attribute {
    name = "request_id"
    type = "S"
  }

  ttl {
    attribute_name = "ttl"
    enabled        = true
  }
}

# Finalize offline timeouts; DynamoDB TTL only removes old records later.
resource "aws_cloudwatch_event_rule" "attempt_expiry" {
  name                = "${var.thing_name}-attempt-expiry"
  schedule_expression = "rate(1 minute)"
}

resource "aws_cloudwatch_event_target" "attempt_expiry" {
  rule  = aws_cloudwatch_event_rule.attempt_expiry.name
  arn   = aws_lambda_function.card_read.arn
  input = jsonencode({ event_type = "attempt-expiry" })

  depends_on = [aws_lambda_permission.attempt_expiry]
}

resource "aws_lambda_permission" "attempt_expiry" {
  statement_id   = "AllowAttemptExpiry"
  action         = "lambda:InvokeFunction"
  function_name  = aws_lambda_function.card_read.function_name
  principal      = "events.amazonaws.com"
  source_arn     = aws_cloudwatch_event_rule.attempt_expiry.arn
  source_account = data.aws_caller_identity.current.account_id
}
