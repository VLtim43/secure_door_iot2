resource "aws_dynamodb_table" "allowed_cards" {
  name         = "${var.thing_name}-allowed-cards"
  billing_mode = "PAY_PER_REQUEST"
  hash_key     = "RFID_UID"

  attribute {
    name = "RFID_UID"
    type = "S"
  }
}
