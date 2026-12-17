package main

import "errors"

// Enables the platform-independent discovery and isolation tests on Windows.
func launch(launchPlan, []string) error {
	return errors.New(localized("The Proton starter is available only on Linux", "der Proton-Start ist nur unter Linux verfügbar"))
}
