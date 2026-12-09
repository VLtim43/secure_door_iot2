package helpers

import "regexp"

const SyncCodeLength = 1

var syncCodePattern = regexp.MustCompile(`^[A-HJ-NP-Z2-9]+$`)

// ValidSyncCode checks the door sync code format shared by the OLED and app.
func ValidSyncCode(code string) bool {
	return len(code) == SyncCodeLength && syncCodePattern.MatchString(code)
}
