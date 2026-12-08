package helpers

import "regexp"

var syncCodePattern = regexp.MustCompile(`^[A-HJ-NP-Z2-9]{8}$`)

// ValidSyncCode checks the door sync code format shared by the OLED and app.
func ValidSyncCode(code string) bool {
	return syncCodePattern.MatchString(code)
}
