package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"strings"
	"time"
)

const (
	appID      = "287450"
	buildID    = "14787288"
	gameSHA256 = "30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079"
	gameEXE    = "riseofnations.exe"
	launcher   = "RONModBaseLauncher.exe"
	dll        = "RONModBase.dll"
	config     = "RONModBase.ini"
	verb       = "waitforexitandrun"
	// Used only to offer a Steam installation when no usable Proton is present.
	bootstrapProton = "4628710"
)

func useGerman() bool {
	switch strings.ToLower(os.Getenv("RONMODBASE_LANG")) {
	case "de":
		return true
	case "en":
		return false
	}
	// Match Linux message locale precedence without changing the environment inherited by Proton.
	for _, key := range []string{"LC_ALL", "LC_MESSAGES", "LANG"} {
		if locale := strings.ToLower(os.Getenv(key)); locale != "" {
			return locale == "de" || (len(locale) > 2 && locale[:2] == "de" && strings.ContainsRune("_-.@", rune(locale[2])))
		}
	}
	return false
}

func localized(english, german string) string {
	if useGerman() {
		return german
	}
	return english
}

type launchPlan struct {
	packageDir, steam, game, state, profile string
	tools                                   toolPair
	workshopArgs, workshopFolders           []string
	managed                                 bool
}

func (plan launchPlan) workshopManagement() bool {
	return len(plan.workshopArgs) != 0 && plan.workshopArgs[0] != "--no-workshop"
}

func workshopFlags(flags *flag.FlagSet, checkOnly bool) ([]string, error) {
	var args []string
	var modes int
	var err error
	flags.Visit(func(option *flag.Flag) {
		value := option.Value.String()
		switch option.Name {
		case "no-workshop", "workshop-status":
			if value == "true" {
				args = append(args, "--"+option.Name)
				modes++
			}
		case "workshop-approve", "workshop-revoke":
			if value == "" {
				err = fmt.Errorf(localized("-%s requires a Workshop selection", "-%s benötigt eine Workshop-Auswahl"), option.Name)
			}
			args = append(args, "--"+option.Name, value)
			modes++
		}
	})
	if modes > 1 || (checkOnly && modes != 0) {
		return nil, errors.New(localized("Select one Workshop mode and run it separately from -check-only", "einen Workshop-Modus wählen und getrennt von -check-only ausführen"))
	}
	return args, err
}

func workshopFoldersFor(libraries []string) ([]string, error) {
	var folders []string
	for _, library := range libraries {
		folder := filepath.Join(library, "steamapps", "workshop", "content", appID)
		info, err := os.Stat(folder)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return nil, err
		}
		if !info.IsDir() {
			continue
		}
		folder, err = filepath.EvalSymlinks(folder)
		if err != nil {
			return nil, err
		}
		if !slices.Contains(folders, folder) {
			folders = append(folders, folder)
		}
	}
	return folders, nil
}

func matchesHash(path, want string) bool {
	file, err := os.Open(path)
	if err != nil {
		return false
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil || !info.Mode().IsRegular() {
		return false
	}
	hash := sha256.New()
	_, err = io.Copy(hash, file)
	return err == nil && hex.EncodeToString(hash.Sum(nil)) == want
}

func containsPath(parent, child string) bool {
	relative, err := filepath.Rel(parent, child)
	return err == nil && relative != ".." && !strings.HasPrefix(relative, ".."+string(filepath.Separator))
}

func verifyPackage(path string) error {
	var manifest struct {
		GameHash string `json:"game_sha256"`
		Files    []struct {
			Name string `json:"name"`
			Hash string `json:"sha256"`
		} `json:"files"`
	}
	data, err := os.ReadFile(filepath.Join(path, "manifest.json"))
	if err != nil {
		return err
	}
	if err := json.Unmarshal([]byte(strings.TrimPrefix(string(data), "\ufeff")), &manifest); err != nil {
		return err
	}
	if manifest.GameHash != gameSHA256 {
		return fmt.Errorf(localized("The package must target Steam build %s", "das Paket muss Steam-Build %s erwarten"), buildID)
	}
	seen := make(map[string]bool)
	for _, entry := range manifest.Files {
		if !fs.ValidPath(entry.Name) || entry.Name == "." || strings.ContainsAny(entry.Name, `:\`) || seen[entry.Name] {
			return fmt.Errorf(localized("Invalid package path %q", "ungültiger Paketpfad %q"), entry.Name)
		}
		file, err := filepath.EvalSymlinks(filepath.Join(path, filepath.FromSlash(entry.Name)))
		if err != nil || !containsPath(path, file) || !matchesHash(file, entry.Hash) {
			return fmt.Errorf(localized("Package file does not match the manifest: %s", "Paketdatei entspricht dem Manifest nicht: %s"), entry.Name)
		}
		seen[entry.Name] = true
	}
	for _, name := range []string{launcher, dll} {
		if !seen[name] {
			return fmt.Errorf(localized("Package manifest is missing %s", "Paketdatei fehlt im Manifest: %s"), name)
		}
	}
	return nil
}

var profileName = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]*\.ini$`)

func resolveProfile(directory, name string) (string, error) {
	if !profileName.MatchString(name) {
		return "", errors.New(localized("Specify an INI filename from the RONModBase folder", "ein INI-Dateiname aus dem RONModBase-Ordner ist erforderlich"))
	}
	path := filepath.Join(directory, name)
	info, err := os.Lstat(path)
	if err != nil || !info.Mode().IsRegular() {
		return "", fmt.Errorf(localized("Profile not found: %s", "Profil nicht gefunden: %s"), path)
	}
	return path, nil
}

func executable(file string) bool {
	info, err := os.Stat(file)
	return err == nil && info.Mode().IsRegular() && (runtime.GOOS != "linux" || info.Mode().Perm()&0o111 != 0)
}

func findSteam(home string) (string, error) {
	for _, candidate := range []string{".steam/root", ".steam/steam", ".local/share/Steam"} {
		root, err := filepath.EvalSymlinks(filepath.Join(home, filepath.FromSlash(candidate)))
		if err != nil || slices.Contains(strings.Split(root, string(filepath.Separator)), "com.valvesoftware.Steam") || containsPath(filepath.Join(home, "snap"), root) {
			continue
		}
		if info, err := os.Stat(filepath.Join(root, "steamapps")); err == nil && info.IsDir() {
			return root, nil
		}
	}
	return "", errors.New(localized("No native Steam installation found. Flatpak and Snap are currently unsupported", "keine native Steam-Installation gefunden. Flatpak und Snap werden derzeit nicht unterstützt"))
}

func canonical(path string) (string, error) {
	resolved, err := filepath.EvalSymlinks(path)
	if !errors.Is(err, os.ErrNotExist) {
		return resolved, err
	}
	parent := filepath.Dir(path)
	if parent == path {
		return "", err
	}
	resolved, err = canonical(parent)
	if err != nil {
		return "", err
	}
	return filepath.Join(resolved, filepath.Base(path)), nil
}

func stateRoot(home string) string {
	root := os.Getenv("XDG_STATE_HOME")
	if !filepath.IsAbs(root) {
		root = filepath.Join(home, ".local", "state")
	}
	return filepath.Join(root, "ronmodbase", buildID)
}

func launchArguments(plan launchPlan, game, log string, extra []string) []string {
	args := []string{filepath.Join(plan.tools.runtime, "_v2-entry-point"), "--verb=" + verb, "--",
		filepath.Join(plan.tools.proton, "proton"), verb, filepath.Join(plan.packageDir, launcher),
		"--game", filepath.Join(game, gameEXE), "--dll", filepath.Join(plan.packageDir, dll),
		"--config", plan.profile, "--log", log}
	args = append(args, plan.workshopArgs...)
	if plan.managed {
		args = append(args, "--manage-mods")
	}
	return append(append(args, "--"), extra...)
}

func launchEnv(plan launchPlan, game string, inherited []string) []string {
	// Explicitly expose subscriptions from secondary Steam libraries to the container.
	readonly := append([]string{plan.packageDir}, plan.workshopFolders...)
	override := map[string]string{
		"SteamAppId": appID, "SteamGameId": appID, "STEAM_COMPAT_APP_ID": appID,
		"STEAM_COMPAT_CLIENT_INSTALL_PATH": plan.steam, "STEAM_COMPAT_INSTALL_PATH": game,
		"STEAM_COMPAT_DATA_PATH":         filepath.Join(plan.state, "compatdata"),
		"STEAM_COMPAT_SHADER_PATH":       filepath.Join(plan.state, "shadercache"),
		"STEAM_COMPAT_TOOL_PATHS":        plan.tools.proton + ":" + plan.tools.runtime,
		"PROTON_LOG_DIR":                 filepath.Join(plan.state, "logs"),
		"PRESSURE_VESSEL_FILESYSTEMS_RO": strings.Join(readonly, ":"),
		"PRESSURE_VESSEL_FILESYSTEMS_RW": plan.state,
	}
	var env []string
	for _, value := range inherited {
		key, _, _ := strings.Cut(value, "=")
		if _, present := override[key]; present {
			continue
		}
		if key == "WINEPREFIX" || key == "SteamOverlayGameId" ||
			strings.HasPrefix(key, "STEAM_COMPAT_") || strings.HasPrefix(key, "PRESSURE_VESSEL_") {
			continue
		}
		env = append(env, value)
	}
	for key, value := range override {
		env = append(env, key+"="+value)
	}
	return env
}

func copyFile(source, target string) error {
	input, err := os.Open(source)
	if err != nil {
		return err
	}
	defer input.Close()
	output, err := os.OpenFile(target, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	_, copyErr := io.Copy(output, input)
	return errors.Join(copyErr, output.Close())
}

func walkGame(source, destination string) error {
	return filepath.WalkDir(source, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if !entry.IsDir() && !entry.Type().IsRegular() {
			return fmt.Errorf(localized("Unsupported file type in the game folder: %s", "Dateityp im RoN-Spielordner nicht unterstützt: %s"), path)
		}
		if destination == "" {
			return nil
		}
		relative, err := filepath.Rel(source, path)
		if err != nil {
			return err
		}
		target := filepath.Join(destination, relative)
		if entry.IsDir() {
			return os.Mkdir(target, 0o700)
		}
		return copyFile(path, target)
	})
}

func gameCopy(plan launchPlan, verify func(string) bool) (string, error) {
	const marker = ".ronmodbase-source.txt"
	const steamIDFile = "steam_appid.txt"
	target := filepath.Join(plan.state, "game")
	source := plan.game + "\n" + gameSHA256 + "\n"
	if _, err := os.Lstat(target); errors.Is(err, os.ErrNotExist) {
		stage, err := os.MkdirTemp(plan.state, "copy-")
		if err != nil {
			return "", err
		}
		defer os.RemoveAll(stage)
		clone := filepath.Join(stage, "game")
		fmt.Println(localized("RONModBase is creating a separate copy of the Steam game installation.", "RONModBase legt eine eigene Kopie der Steam-Spielinstallation an."))
		if err := walkGame(plan.game, clone); err != nil {
			return "", err
		}
		if !verify(clone) || !verify(plan.game) {
			return "", errors.New(localized("The game executable changed while it was being copied", "die Spiel-EXE hat sich beim Kopieren geändert"))
		}
		if _, err := os.Lstat(filepath.Join(clone, marker)); !errors.Is(err, os.ErrNotExist) {
			return "", errors.New(localized("The Steam game already contains the internal identity marker", "Steam-Spiel enthält bereits den internen Identitätsmarker"))
		}
		if err := os.WriteFile(filepath.Join(clone, marker), []byte(source), 0o600); err != nil {
			return "", err
		}
		if err := os.WriteFile(filepath.Join(clone, steamIDFile), []byte(appID+"\n"), 0o600); err != nil {
			return "", err
		}
		if err := os.Rename(clone, target); err != nil {
			return "", err
		}
	} else if err != nil {
		return "", err
	}
	if err := walkGame(target, ""); err != nil {
		return "", err
	}
	identity, identityErr := os.ReadFile(filepath.Join(target, marker))
	steamID, steamIDErr := os.ReadFile(filepath.Join(target, steamIDFile))
	if identityErr != nil || steamIDErr != nil || string(identity) != source || strings.TrimSpace(string(steamID)) != appID || !verify(target) {
		return "", errors.New(localized("The existing RONModBase game copy does not match this Steam installation", "die vorhandene RONModBase-Spielkopie entspricht nicht dieser Steam-Installation"))
	}
	return target, nil
}

func reportedSuccess(code int, log string) bool {
	if code != 0 && code != 8008%256 {
		return false
	}
	data, err := os.ReadFile(log)
	if err != nil {
		return false
	}
	lines := strings.Split(strings.ReplaceAll(string(data), "\r\n", "\n"), "\n")
	if !slices.Contains(lines, "APPLICATION_RELEASED") {
		return false
	}
	return slices.Contains(lines, "APPLICATION_EXIT=8008") ||
		(code == 0 && slices.Contains(lines, "APPLICATION_EXIT=0"))
}

func reportedLauncherMarker(code int, log string, marker string) bool {
	if code != 0 {
		return false
	}
	data, err := os.ReadFile(log)
	return err == nil && slices.Contains(strings.Split(strings.ReplaceAll(string(data), "\r\n", "\n"), "\n"), marker)
}

func openSteamURI(uri string) error {
	command := exec.Command("steam", uri)
	if err := command.Start(); err != nil {
		return err
	}
	return command.Process.Release()
}

func missingTool(app, name string, checkOnly bool) error {
	uri := "steam://install/" + app
	if checkOnly {
		return fmt.Errorf(localized("%s is missing. Steam installation link: %s", "%s fehlt. Steam-Installation: %s"), name, uri)
	}
	if err := openSteamURI(uri); err != nil {
		return fmt.Errorf(localized("%s is missing. Open %s in Steam, then restart RONModBase", "%s fehlt. In Steam %s öffnen und danach RONModBase erneut starten"), name, uri)
	}
	return fmt.Errorf(localized("%s is missing. Finish installing it in Steam, then restart RONModBase", "%s fehlt. Bitte die Installation in Steam abschließen und RONModBase erneut starten"), name)
}

func notify(failure error) {
	text := "RONModBase\n\n" + failure.Error() + "\n"
	var log string
	cache, err := os.UserCacheDir()
	if err == nil && filepath.IsAbs(cache) {
		dir := filepath.Join(cache, "ronmodbase")
		if os.MkdirAll(dir, 0o700) == nil {
			if file, err := os.CreateTemp(dir, localized("Startup-error-*.txt", "Startfehler-*.txt")); err == nil {
				_, _ = file.WriteString(time.Now().Format(time.RFC3339) + "\n\n" + text)
				_ = file.Close()
				log = file.Name()
			}
		}
	}
	if log != "" {
		text += localized("\nStartup log: ", "\nStartprotokoll: ") + log
	}
	if os.Getenv("DISPLAY") == "" && os.Getenv("WAYLAND_DISPLAY") == "" {
		return
	}
	for _, args := range [][]string{{"zenity", "--error", "--no-markup", "--title=RONModBase", "--text=" + text},
		{"kdialog", "--title", "RONModBase", "--error", strings.NewReplacer("&", "&amp;", "<", "&lt;", ">", "&gt;").Replace(text)}} {
		if exec.Command(args[0], args[1:]...).Run() == nil {
			return
		}
	}
	if log != "" && exec.Command("xdg-open", log).Run() == nil {
		return
	}
	_ = exec.Command("notify-send", "RONModBase", text).Run()
}

func run() error {
	checkOnly := flag.Bool("check-only", false, localized("Check the package, game and installed Steam tools", "Paket, Spiel und installierte Steam-Tools prüfen"))
	profile := flag.String("profile", config, localized("INI profile from the RONModBase folder", "INI-Profil aus dem RONModBase-Ordner"))
	flag.Bool("no-workshop", false, localized("Start the game without native Workshop add-ons", "Spiel ohne native Workshop-Zusatzpakete starten"))
	flag.Bool("workshop-status", false, localized("Show Workshop packages and their approval status", "Workshop-Pakete und Freigabe anzeigen"))
	flag.String("workshop-approve", "", localized("Approve Workshop content using ITEM=SHA256", "Workshop-Inhalt über ITEM=SHA256 freigeben"))
	flag.String("workshop-revoke", "", localized("Revoke Workshop approval using ITEM", "Workshop-Freigabe über ITEM widerrufen"))
	flag.Parse()
	workshopArgs, err := workshopFlags(flag.CommandLine, *checkOnly)
	if err != nil {
		return err
	}
	if runtime.GOOS != "linux" || os.Getenv("SNAP") != "" {
		return errors.New(localized("This starter requires x86-64 Linux with native Steam", "dieser Starter ist für x86-64-Linux mit nativem Steam vorgesehen"))
	}
	if _, err := os.Stat("/.flatpak-info"); err == nil {
		return errors.New(localized("This starter requires native Steam outside Flatpak", "dieser Starter benötigt natives Steam außerhalb von Flatpak"))
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return err
	}
	self, err := os.Executable()
	if err != nil {
		return err
	}
	self, err = filepath.EvalSymlinks(self)
	if err != nil {
		return err
	}
	plan := launchPlan{packageDir: filepath.Dir(self), workshopArgs: workshopArgs}
	plan.managed = !plan.workshopManagement()
	flag.Visit(func(option *flag.Flag) {
		if option.Name == "profile" {
			plan.managed = false
		}
	})
	if plan.workshopManagement() && len(flag.Args()) != 0 {
		return errors.New(localized("Workshop commands do not accept game arguments", "Workshop-Befehle akzeptieren keine Spielargumente"))
	}
	if err := verifyPackage(plan.packageDir); err != nil {
		return err
	}
	if plan.profile, err = resolveProfile(plan.packageDir, *profile); err != nil {
		return err
	}
	if plan.steam, err = findSteam(home); err != nil {
		return err
	}
	libraries, err := librariesFor(plan.steam)
	if err != nil {
		return err
	}
	apps := installedApps(libraries)
	if plan.game, err = verifiedGame(apps); err != nil {
		return err
	}
	tools, missingRuntime := resolveTools(apps, configuredTool(plan.steam))
	if tools.proton == "" {
		if missingRuntime != "" {
			return missingTool(missingRuntime, "Steam Linux Runtime "+missingRuntime, *checkOnly)
		}
		return missingTool(bootstrapProton, localized("A compatible version of Steam Proton", "Ein verwendbares Steam-Proton"), *checkOnly)
	}
	plan.tools = tools
	if plan.state, err = canonical(stateRoot(home)); err != nil {
		return err
	}
	protected := []string{plan.packageDir, plan.steam, plan.game, plan.tools.proton, plan.tools.runtime}
	for _, library := range libraries {
		protected = append(protected, filepath.Join(library, "steamapps"))
	}
	for _, path := range protected {
		path, err = canonical(path)
		if err != nil {
			return err
		}
		if containsPath(plan.state, path) || containsPath(path, plan.state) {
			return errors.New(localized("Keep the RONModBase data directory separate from Steam, the game and the package", "RONModBase-Datenverzeichnis muss getrennt von Steam, Spiel und Paket liegen"))
		}
	}
	for _, path := range []string{plan.state, plan.packageDir, plan.tools.proton, plan.tools.runtime} {
		if strings.Contains(path, ":") {
			return errors.New(localized("Proton file paths containing a colon are unsupported", "Proton-Dateipfade mit Doppelpunkt werden nicht unterstützt"))
		}
	}
	if *checkOnly {
		fmt.Printf(localized("Verified Steam build %s, package and Steam tools.\nGame: %s\nProton: %s\nRuntime: %s\nRONModBase data: %s\n", "Steam-Build %s, Paket und Steam-Tools geprüft.\nSpiel: %s\nProton: %s\nRuntime: %s\nRONModBase-Daten: %s\n"), buildID, plan.game, plan.tools.name, plan.tools.runtime, plan.state)
		return nil
	}
	if !slices.Contains(plan.workshopArgs, "--no-workshop") {
		if plan.workshopFolders, err = workshopFoldersFor(libraries); err != nil {
			return err
		}
		for _, folder := range plan.workshopFolders {
			if strings.Contains(folder, ":") {
				return fmt.Errorf(localized("Proton Workshop paths containing a colon are unsupported: %s", "Proton-Workshop-Pfad mit Doppelpunkt wird nicht unterstützt: %s"), folder)
			}
		}
	}
	if plan.managed {
		// The package directory is mounted read-only inside the Proton container.
		if err := os.Mkdir(filepath.Join(plan.packageDir, "patch-mods"), 0o755); err != nil && !errors.Is(err, os.ErrExist) {
			return fmt.Errorf(localized("Could not create the patch mods folder: %w", "Patch-Mods-Ordner konnte nicht angelegt werden: %w"), err)
		}
	}
	return launch(plan, flag.Args())
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, "RONModBase:", err)
		if len(os.Args) == 1 {
			notify(err)
		}
		os.Exit(1)
	}
}
