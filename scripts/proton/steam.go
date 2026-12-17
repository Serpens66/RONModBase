package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"text/scanner"
)

type kv map[string]any

func (v kv) child(key string) kv {
	child, _ := v[strings.ToLower(key)].(kv)
	return child
}

func (v kv) value(key string) string {
	value, _ := v[strings.ToLower(key)].(string)
	return value
}

func readVDF(path string) (kv, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var scan scanner.Scanner
	scan.Init(strings.NewReader(strings.TrimPrefix(string(data), "\ufeff")))
	scan.Mode = scanner.ScanStrings | scanner.ScanIdents | scanner.ScanInts |
		scanner.ScanComments | scanner.SkipComments
	// KV strings only unescape backslash and double quote. Other slashes are literal.
	scan.Error = func(*scanner.Scanner, string) {}
	tokenText := func() string {
		raw := scan.TokenText()
		if len(raw) >= 2 && raw[0] == '"' && raw[len(raw)-1] == '"' {
			return strings.NewReplacer(`\\`, `\`, `\"`, `"`).Replace(raw[1 : len(raw)-1])
		}
		return raw
	}
	var parse func(bool, int) (kv, error)
	parse = func(nested bool, depth int) (kv, error) {
		if depth > 64 {
			return nil, fmt.Errorf(localized("Steam file nested too deeply: %s", "Steam-Datei zu tief verschachtelt: %s"), path)
		}
		values := make(kv)
		for {
			token := scan.Scan()
			if token == scanner.EOF || token == '}' {
				if nested == (token == '}') {
					return values, nil
				}
				return nil, fmt.Errorf(localized("Invalid Steam file: %s", "ungültige Steam-Datei: %s"), path)
			}
			key := strings.ToLower(tokenText())
			switch scan.Scan() {
			case '{':
				child, err := parse(true, depth+1)
				if err != nil {
					return nil, err
				}
				values[key] = child
			case scanner.String, scanner.Ident, scanner.Int:
				values[key] = tokenText()
			default:
				return nil, fmt.Errorf(localized("Invalid Steam entry %q in %s", "ungültiger Steam-Eintrag %q in %s"), key, path)
			}
		}
	}
	return parse(false, 0)
}

type steamApp struct {
	id, name, build, directory string
}

func librariesFor(steam string) ([]string, error) {
	paths := []string{steam}
	data, err := readVDF(filepath.Join(steam, "steamapps", "libraryfolders.vdf"))
	if errors.Is(err, os.ErrNotExist) {
		return paths, nil
	}
	if err != nil {
		return nil, err
	}
	for _, entry := range data.child("libraryfolders") {
		folder, _ := entry.(kv)
		if path := folder.value("path"); filepath.IsAbs(path) {
			if path, err = filepath.EvalSymlinks(path); err == nil && !slices.Contains(paths, path) {
				paths = append(paths, path)
			}
		}
	}
	slices.Sort(paths[1:])
	return paths, nil
}

func installedApps(libraries []string) []steamApp {
	var apps []steamApp
	for _, library := range libraries {
		steamapps := filepath.Join(library, "steamapps")
		files, _ := filepath.Glob(filepath.Join(steamapps, "appmanifest_*.acf"))
		for _, file := range files {
			manifest, err := readVDF(file)
			if err != nil {
				continue
			}
			app := manifest.child("AppState")
			id, folder := app.value("appid"), app.value("installdir")
			if !appIDPattern.MatchString(id) || filepath.Base(file) != "appmanifest_"+id+".acf" ||
				folder == "" || folder == "." || folder == ".." || strings.ContainsAny(folder, `/\`) {
				continue
			}
			apps = append(apps, steamApp{id, app.value("name"), app.value("buildid"), filepath.Join(steamapps, "common", folder)})
		}
	}
	return apps
}

func verifiedGame(apps []steamApp) (string, error) {
	var game string
	for _, app := range apps {
		if app.id != appID || app.build != buildID || !matchesHash(filepath.Join(app.directory, gameEXE), gameSHA256) {
			continue
		}
		path, err := filepath.EvalSymlinks(app.directory)
		if err != nil {
			continue
		}
		if game != "" && game != path {
			return "", fmt.Errorf(localized("Found multiple Steam installations of Rise of Nations build %s", "mehrere Steam-Installationen von Rise of Nations mit Build %s"), buildID)
		}
		game = path
	}
	if game == "" {
		return "", fmt.Errorf(localized("Steam game %s with the original executable for build %s was not found", "Steam-Spiel %s mit unveränderter EXE aus Build %s fehlt"), appID, buildID)
	}
	return game, nil
}

type toolPair struct {
	proton, runtime, name string
}

var (
	appIDPattern   = regexp.MustCompile(`^[1-9][0-9]{0,9}$`)
	versionPattern = regexp.MustCompile(`(?i)^proton\s+([0-9]+)\.([0-9]+)`)
)

func requiredRuntime(path string) string {
	// Valve's newer multi-architecture releases provide an x86-64-specific manifest.
	for _, name := range []string{"toolmanifest_x86_64.vdf", "toolmanifest.vdf", "toolmanifest_runtime.vdf"} {
		manifest, err := readVDF(filepath.Join(path, name))
		if err == nil {
			tool := manifest.child("manifest")
			if tool == nil {
				tool = manifest
			}
			id := tool.value("require_tool_appid")
			if appIDPattern.MatchString(id) && strings.HasPrefix(tool.value("commandline"), "/proton ") {
				return id
			}
			return ""
		}
		if !errors.Is(err, os.ErrNotExist) {
			return ""
		}
	}
	return ""
}

func configuredTool(steam string) string {
	config, err := readVDF(filepath.Join(steam, "config", "config.vdf"))
	if err != nil {
		return ""
	}
	mapping := config.child("InstallConfigStore").child("Software").child("Valve").child("Steam").child("CompatToolMapping")
	return mapping.child(appID).value("name")
}

func toolRank(name, configured string) int {
	if match := versionPattern.FindStringSubmatch(name); match != nil {
		major, _ := strconv.Atoi(match[1])
		minor, _ := strconv.Atoi(match[2])
		if (minor == 0 && configured == fmt.Sprintf("proton_%d", major)) ||
			configured == fmt.Sprintf("proton_%d%d", major, minor) {
			return 1000002
		}
		return 2 + major*1000 + minor
	}
	if strings.EqualFold(name, "Proton Experimental") && (configured == "proton-experimental" || configured == "proton_experimental") {
		return 1000002
	}
	return 1
}

func resolveTools(apps []steamApp, configured string) (toolPair, string) {
	var best toolPair
	var bestScore, missingScore int
	var missingRuntime string
	for _, app := range apps {
		if !strings.HasPrefix(strings.ToLower(app.name), "proton ") || !executable(filepath.Join(app.directory, "proton")) {
			continue
		}
		id := requiredRuntime(app.directory)
		if id == "" {
			continue
		}
		score := toolRank(app.name, configured)
		for _, runtime := range apps {
			if runtime.id != id || !strings.HasPrefix(strings.ToLower(runtime.name), "steam linux runtime") ||
				!executable(filepath.Join(runtime.directory, "_v2-entry-point")) {
				continue
			}
			if score > bestScore {
				best = toolPair{app.directory, runtime.directory, app.name}
				bestScore = score
			}
			id = ""
			break
		}
		if id != "" && score > missingScore {
			missingRuntime, missingScore = id, score
		}
	}
	return best, missingRuntime
}
