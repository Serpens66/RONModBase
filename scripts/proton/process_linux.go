package main

import (
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"
)

func steamRunning(root string) bool {
	processes, _ := filepath.Glob("/proc/[0-9]*/comm")
	for _, comm := range processes {
		info, err := os.Stat(comm)
		if err != nil || info.Sys().(*syscall.Stat_t).Uid != uint32(os.Getuid()) {
			continue
		}
		name, _ := os.ReadFile(comm)
		if strings.TrimSpace(string(name)) != "steam" {
			continue
		}
		process := filepath.Dir(comm)
		if _, err := os.Stat(filepath.Join(process, "root", ".flatpak-info")); err == nil {
			continue
		}
		if path, err := os.Readlink(filepath.Join(process, "exe")); err == nil && containsPath(root, path) {
			return true
		}
	}
	return false
}

func waitForSteam(root string) error {
	if steamRunning(root) {
		return nil
	}
	path, err := exec.LookPath("steam")
	if err != nil {
		return errors.New(localized("Sign in to native Steam with the same user account", "nativen Steam-Client im selben Benutzerkonto anmelden"))
	}
	command := exec.Command(path, "steam://open/main")
	if err := command.Start(); err != nil {
		return fmt.Errorf(localized("Could not open Steam: %w", "Steam-Client konnte nicht geöffnet werden: %w"), err)
	}
	_ = command.Process.Release()
	for i := 0; i < 30; i++ {
		time.Sleep(time.Second)
		if steamRunning(root) {
			return nil
		}
	}
	return errors.New(localized("Steam was not detected. Sign in, then restart RONModBase", "Steam-Client wurde noch nicht erkannt. Nach der Anmeldung RONModBase erneut starten"))
}

func plainDirectory(path string) error {
	if err := os.Mkdir(path, 0o700); err != nil && !errors.Is(err, os.ErrExist) {
		return err
	}
	info, err := os.Lstat(path)
	if err != nil {
		return err
	}
	if !info.IsDir() || info.Sys().(*syscall.Stat_t).Uid != uint32(os.Getuid()) || info.Mode().Perm()&0o022 != 0 {
		return fmt.Errorf(localized("The data directory must belong to the current user and allow only private write access: %s", "Datenverzeichnis muss dem aktuellen Benutzer gehören und privat beschreibbar sein: %s"), path)
	}
	return nil
}

func launch(plan launchPlan, args []string) error {
	if err := waitForSteam(plan.steam); err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(plan.state), 0o700); err != nil {
		return err
	}
	if err := plainDirectory(plan.state); err != nil {
		return err
	}
	lock, err := os.OpenFile(filepath.Join(plan.state, "launch.lock"), os.O_CREATE|os.O_RDWR|syscall.O_NOFOLLOW, 0o600)
	if err != nil {
		return err
	}
	defer lock.Close()
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		return fmt.Errorf(localized("Could not lock the RONModBase data directory exclusively: %w", "RONModBase-Datenverzeichnis konnte nicht exklusiv gesperrt werden: %w"), err)
	}
	for _, name := range []string{"compatdata", "shadercache", "logs"} {
		if err := plainDirectory(filepath.Join(plan.state, name)); err != nil {
			return err
		}
	}
	if info, err := os.Lstat(filepath.Join(plan.state, "compatdata", "pfx")); err == nil && !info.IsDir() {
		return errors.New(localized("The RONModBase prefix requires its own directory", "der RONModBase-Prefix muss ein eigenes Verzeichnis sein"))
	} else if err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	game, err := gameCopy(plan, func(path string) bool {
		return matchesHash(filepath.Join(path, gameEXE), gameSHA256)
	})
	if err != nil {
		return err
	}
	logs := filepath.Join(plan.state, "logs")
	output, err := os.CreateTemp(logs, "RONModBase-*-Proton.txt")
	if err != nil {
		return err
	}
	defer output.Close()
	log := strings.TrimSuffix(output.Name(), "-Proton.txt") + ".log"
	argv := launchArguments(plan, game, log, args)
	command := exec.Command(argv[0], argv[1:]...)
	command.Dir = game
	command.Env = launchEnv(plan, game, os.Environ())
	command.Stdout, command.Stderr = output, output
	if plan.workshopManagement() {
		command.Stdout = io.MultiWriter(os.Stdout, output)
		command.Stderr = io.MultiWriter(os.Stderr, output)
		fmt.Printf(localized("Running Workshop command through Proton. Logs in %s\n", "Workshop-Befehl über Proton ausführen. Protokolle unter %s\n"), logs)
		if err := command.Run(); err != nil {
			return fmt.Errorf(localized("Workshop command failed: %w\nProton: %s\nLauncher: %s", "Workshop-Befehl fehlgeschlagen: %w\nProton: %s\nLauncher: %s"), err, output.Name(), log)
		}
		if !reportedLauncherMarker(0, log, "WORKSHOP_COMMAND_STATUS=0") {
			return fmt.Errorf(localized("The RONModBase launcher did not confirm the Workshop command\nProton: %s\nLauncher: %s", "der RONModBase-Launcher hat den Workshop-Befehl nicht bestätigt\nProton: %s\nLauncher: %s"), output.Name(), log)
		}
		return nil
	}
	fmt.Printf(localized("Starting the game with Proton. Logs in %s\n", "Spiel und Proton starten. Protokolle unter %s\n"), logs)
	if err := command.Run(); err != nil {
		var exit *exec.ExitError
		if errors.As(err, &exit) && reportedSuccess(exit.ExitCode(), log) {
			return nil
		}
		return fmt.Errorf(localized("Proton launch failed: %w\nProton: %s\nLauncher: %s", "Proton-Start fehlgeschlagen: %w\nProton: %s\nLauncher: %s"), err, output.Name(), log)
	}
	if plan.managed && reportedLauncherMarker(0, log, "MOD_MANAGER_CANCELLED") {
		return nil
	}
	if !reportedSuccess(0, log) {
		return fmt.Errorf(localized("The RONModBase launcher did not confirm a complete game session\nProton: %s\nLauncher: %s", "der RONModBase-Launcher hat keinen vollständigen Spieldurchlauf bestätigt\nProton: %s\nLauncher: %s"), output.Name(), log)
	}
	return nil
}
