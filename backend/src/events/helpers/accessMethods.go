package helpers

// SupportedAccessMethods validates a bounded RFID-first sequence without repeats.
func SupportedAccessMethods(methods []string) bool {
	if len(methods) == 0 || len(methods) > 8 || methods[0] != "rfid" {
		return false
	}
	seen := map[string]bool{"rfid": true}
	for _, method := range methods[1:] {
		if method != "totp" || seen[method] {
			return false
		}
		seen[method] = true
	}
	return true
}
