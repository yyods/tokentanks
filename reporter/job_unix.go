//go:build unix

package main

import (
	"errors"
	"os"
)

func mayInstall() error {
	if os.Getuid() == 0 && os.Getenv("SUDO_USER") != "" {
		return errors.New("it works without sudo, and with it, it would be there for another user")
	}
	return nil
}
