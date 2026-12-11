package helpers

import (
	"crypto/hmac"
	"crypto/sha1"
	"encoding/base32"
	"encoding/binary"
	"fmt"
	"time"
)

// ValidTOTP checks the current 30-second code and adjacent steps for clock skew.
func ValidTOTP(secret, code string) bool {
	if len(code) != 6 {
		return false
	}
	for _, digit := range code {
		if digit < '0' || digit > '9' {
			return false
		}
	}
	key, err := base32.StdEncoding.DecodeString(secret)
	if err != nil || len(key) != 5 {
		return false
	}
	step := time.Now().Unix() / 30
	for offset := int64(-1); offset <= 1; offset++ {
		var counter [8]byte
		binary.BigEndian.PutUint64(counter[:], uint64(step+offset))
		mac := hmac.New(sha1.New, key)
		mac.Write(counter[:])
		sum := mac.Sum(nil)
		index := sum[len(sum)-1] & 0x0f
		value := binary.BigEndian.Uint32(sum[index:index+4]) & 0x7fffffff
		if hmac.Equal([]byte(code), []byte(fmt.Sprintf("%06d", value%1000000))) {
			return true
		}
	}
	return false
}
