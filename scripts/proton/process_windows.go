package main

import "errors"

// Enables the platform-independent discovery and isolation tests on Windows.
func launch(launchPlan, []string) error {
	return errors.New("der Proton-Start ist nur unter Linux verfügbar")
}
