moved {
  from = aws_dynamodb_table.claims
  to   = aws_dynamodb_table.door_sync
}

resource "aws_dynamodb_table" "door_sync" {
  name         = "${var.thing_name}-door-sync"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "door"

  attribute {
    name = "door"
    type = "S"
  }

  ttl {
    attribute_name = "expires_at"
    enabled        = true
  }

  lifecycle {
    create_before_destroy = true
  }
}

resource "aws_dynamodb_table" "owners" {
  name         = "${var.thing_name}-owners"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "door"

  attribute {
    name = "door"
    type = "S"
  }
}
