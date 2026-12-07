resource "aws_dynamodb_table" "claims" {
  name         = "${var.thing_name}-claims"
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
}
