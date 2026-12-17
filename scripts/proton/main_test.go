package main

import (
	"crypto/sha256"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func fixture(t *testing.T, path, text string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(text), 0o700); err != nil {
		t.Fatal(err)
	}
}

func appFixture(t *testing.T, library, id, name, directory string) string {
	t.Helper()
	steamapps := filepath.Join(library, "steamapps")
	fixture(t, filepath.Join(steamapps, "appmanifest_"+id+".acf"), fmt.Sprintf(`"AppState" {
		"appid" %q "name" %q "installdir" %q "buildid" "98765"
	}`, id, name, directory))
	return filepath.Join(steamapps, "common", directory)
}

func toolFixture(t *testing.T, directory, file, dependency string) {
	t.Helper()
	fixture(t, filepath.Join(directory, "proton"), "Steam Proton test stub")
	fixture(t, filepath.Join(directory, file), fmt.Sprintf(`"manifest" {
		"version" "2" "commandline" "/proton %%verb%%" "require_tool_appid" %q
	}`, dependency))
}

func TestToolsAcrossLibraries(t *testing.T) {
	steam, err := filepath.EvalSymlinks(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	other, err := filepath.EvalSymlinks(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	fixture(t, filepath.Join(steam, "steamapps", "libraryfolders.vdf"), fmt.Sprintf(`"libraryfolders" {
		// The second location can contain a runtime while Proton is installed elsewhere.
		"1" { "path" %q "apps" { "1628350" "32768" } }
	}`, other))
	p10 := appFixture(t, steam, "3658110", "Proton 10.0", "Proton 10.0")
	p11 := appFixture(t, steam, "4628710", "Proton 11.0", "Proton 11.0")
	tool := appFixture(t, other, "1628350", "Steam Linux Runtime 3.0 (sniper)", "SteamLinuxRuntime_sniper")
	toolFixture(t, p10, "toolmanifest.vdf", "1628350")
	toolFixture(t, p11, "toolmanifest_x86_64.vdf", "4183110")
	fixture(t, filepath.Join(tool, "_v2-entry-point"), "runtime test stub")
	libraries, err := librariesFor(steam)
	if err != nil || len(libraries) != 2 {
		t.Fatalf("libraries: %v, %v", libraries, err)
	}
	pair, missing := resolveTools(installedApps(libraries), "")
	if pair.proton != p10 || pair.runtime != tool || missing != "4183110" {
		t.Fatalf("pair: %#v; missing: %q", pair, missing)
	}
	newRuntime := appFixture(t, other, "4183110", "Steam Linux Runtime 4.0", "SteamLinuxRuntime_4")
	fixture(t, filepath.Join(newRuntime, "_v2-entry-point"), "new runtime test stub")
	pair, missing = resolveTools(installedApps(libraries), "")
	if pair.proton != p11 || pair.runtime != newRuntime || missing != "" {
		t.Fatalf("newest installed pair: %#v; missing: %q", pair, missing)
	}
	fixture(t, filepath.Join(steam, "config", "config.vdf"), `"InstallConfigStore" {
		"Software" { "Valve" { "Steam" { "CompatToolMapping" {
			"287450" { "name" "proton_10" "config" "" }
		}}}}
	}`)
	pair, _ = resolveTools(installedApps(libraries), configuredTool(steam))
	if pair.proton != p10 || pair.runtime != tool {
		t.Fatalf("configured pair: %#v", pair)
	}
}

func TestToolManifestArchitectures(t *testing.T) {
	path := t.TempDir()
	toolFixture(t, path, "toolmanifest_runtime.vdf", "1628350")
	if id := requiredRuntime(path); id != "1628350" {
		t.Fatalf("Proton runtime manifest: %q", id)
	}
	toolFixture(t, path, "toolmanifest_x86_64.vdf", "4183110")
	toolFixture(t, path, "toolmanifest_arm64.vdf", "4185400")
	if id := requiredRuntime(path); id != "4183110" {
		t.Fatalf("Proton x86-64 runtime manifest: %q", id)
	}
}

func TestMissingTools(t *testing.T) {
	steam := t.TempDir()
	p := appFixture(t, steam, "3658110", "Proton 10.0", "Proton 10.0")
	toolFixture(t, p, "toolmanifest.vdf", "1628350")
	if pair, missing := resolveTools(installedApps([]string{steam}), ""); pair.proton != "" || missing != "1628350" {
		t.Fatalf("pair: %#v; missing: %q", pair, missing)
	}
}

func TestReleaseManifest(t *testing.T) {
	// Match the resolved executable directory used by run, including Windows 8.3 temp paths.
	root, err := filepath.EvalSymlinks(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	manifest := filepath.Join(root, "manifest.json")
	var fileEntries []string
	for _, name := range []string{launcher, dll} {
		fixture(t, filepath.Join(root, name), name)
		fileEntries = append(fileEntries, fmt.Sprintf(`{"name":%q,"sha256":"%x"}`, name, sha256.Sum256([]byte(name))))
	}
	body := fmt.Sprintf(`{"game_sha256":%q,"files":[%s]}`, gameSHA256, strings.Join(fileEntries, ","))
	fixture(t, manifest, body)
	if err := verifyPackage(root); err != nil {
		t.Fatal(err)
	}
	fixture(t, manifest, strings.Replace(body, launcher, "../"+launcher, 1))
	if err := verifyPackage(root); err == nil {
		t.Fatal("accepted package traversal")
	}
	fixture(t, manifest, body)
	fixture(t, filepath.Join(root, dll), "damaged")
	if err := verifyPackage(root); err == nil {
		t.Fatal("accepted invalid DLL hash")
	}
}

func TestGameHashMustMatchEvenWithCorrectBuild(t *testing.T) {
	steam := t.TempDir()
	game := appFixture(t, steam, appID, "Rise of Nations", "Rise of Nations")
	manifest := filepath.Join(steam, "steamapps", "appmanifest_"+appID+".acf")
	body, err := os.ReadFile(manifest)
	if err != nil {
		t.Fatal(err)
	}
	fixture(t, manifest, strings.Replace(string(body), "98765", buildID, 1))
	fixture(t, filepath.Join(game, gameEXE), "wrong game executable")
	if _, err := verifiedGame(installedApps([]string{steam})); err == nil {
		t.Fatal("accepted wrong game hash")
	}
}

func TestCloneRetriesAndKeepsOriginal(t *testing.T) {
	game, state := t.TempDir(), t.TempDir()
	fixture(t, filepath.Join(game, gameEXE), "game executable")
	fixture(t, filepath.Join(game, "steam_appid.txt"), "original install hint")
	plan := launchPlan{game: game, state: state}
	if _, err := gameCopy(plan, func(string) bool { return false }); err == nil {
		t.Fatal("accepted a failed clone verification")
	}
	if _, err := os.Stat(filepath.Join(state, "game")); !os.IsNotExist(err) {
		t.Fatalf("failed clone was published: %v", err)
	}
	verify := func(path string) bool {
		return matchesHash(filepath.Join(path, gameEXE), fmt.Sprintf("%x", sha256.Sum256([]byte("game executable"))))
	}
	clone, err := gameCopy(plan, verify)
	if err != nil {
		t.Fatal(err)
	}
	for path, want := range map[string]string{game: "original install hint", clone: appID + "\n"} {
		got, err := os.ReadFile(filepath.Join(path, "steam_appid.txt"))
		if err != nil || string(got) != want {
			t.Fatalf("app id in %s: %q, %v", path, got, err)
		}
	}
	if reused, err := gameCopy(plan, verify); err != nil || reused != clone {
		t.Fatalf("reuse: %q, %v", reused, err)
	}
}

func TestProtonArgumentsAndEnvironment(t *testing.T) {
	plan := launchPlan{packageDir: "Pkg with spaces", profile: "selected.ini", steam: "steam", state: "state", tools: toolPair{proton: "Proton custom dir name", runtime: "Runtime"}}
	args := launchArguments(plan, "game", "log", []string{"-example"})
	if args[0] != filepath.Join("Runtime", "_v2-entry-point") || args[5] != filepath.Join(plan.packageDir, launcher) || args[11] != plan.profile || args[len(args)-1] != "-example" {
		t.Fatalf("launch args: %#v", args)
	}
	if slices.Contains(args, "--manage-mods") {
		t.Fatalf("legacy profile unexpectedly uses manager: %q", args)
	}
	plan.managed = true
	plan.workshopArgs = []string{"--no-workshop"}
	args = launchArguments(plan, "game", "log", []string{"-example"})
	if !slices.Equal(args[len(args)-4:], []string{"--no-workshop", "--manage-mods", "--", "-example"}) {
		t.Fatalf("manager mode and Workshop override must precede the game tail: %q", args)
	}
	env := launchEnv(plan, "game", []string{"WINEPREFIX=legacy", "STEAM_COMPAT_DATA_PATH=vanilla", "DISPLAY=:0"})
	for _, value := range []string{"SteamAppId=" + appID, "STEAM_COMPAT_DATA_PATH=" + filepath.Join("state", "compatdata"), "DISPLAY=:0"} {
		if !slices.Contains(env, value) {
			t.Fatalf("environment missing %q in %#v", value, env)
		}
	}
	if slices.Contains(env, "WINEPREFIX=legacy") || slices.Contains(env, "STEAM_COMPAT_DATA_PATH=vanilla") {
		t.Fatalf("shared prefix inherited: %#v", env)
	}
}

func TestNormalExitRequiresLauncherEvidence(t *testing.T) {
	log := filepath.Join(t.TempDir(), "launcher.log")
	if reportedSuccess(72, log) || reportedSuccess(0, log) {
		t.Fatal("accepted normal exit without evidence")
	}
	fixture(t, log, "APPLICATION_RELEASED\r\nAPPLICATION_EXIT=8008\r\n")
	if !reportedSuccess(72, log) || !reportedSuccess(0, log) {
		t.Fatal("rejected a confirmed normal exit")
	}
	fixture(t, log, "APPLICATION_RELEASED\r\nAPPLICATION_EXIT=125\r\n")
	if reportedSuccess(0, log) {
		t.Fatal("accepted a game failure masked by Proton's exit status")
	}
}

func TestWorkshopFlagsAndLauncherArguments(t *testing.T) {
	for _, test := range []struct {
		name                            string
		input                           []string
		want                            []string
		checkOnly, management, rejected bool
	}{
		{name: "default"},
		{name: "disabled", input: []string{"-no-workshop"}, want: []string{"--no-workshop"}},
		{name: "status", input: []string{"-workshop-status"}, want: []string{"--workshop-status"}, management: true},
		{name: "approve", input: []string{"-workshop-approve", "12=digest"}, want: []string{"--workshop-approve", "12=digest"}, management: true},
		{name: "revoke", input: []string{"-workshop-revoke", "12"}, want: []string{"--workshop-revoke", "12"}, management: true},
		{name: "empty approve", input: []string{"-workshop-approve="}, rejected: true},
		{name: "two modes", input: []string{"-no-workshop", "-workshop-status"}, rejected: true},
		{name: "check combined", input: []string{"-workshop-status"}, checkOnly: true, rejected: true},
	} {
		t.Run(test.name, func(t *testing.T) {
			flags := flag.NewFlagSet(test.name, flag.ContinueOnError)
			flags.Bool("no-workshop", false, "")
			flags.Bool("workshop-status", false, "")
			flags.String("workshop-approve", "", "")
			flags.String("workshop-revoke", "", "")
			if err := flags.Parse(test.input); err != nil {
				t.Fatal(err)
			}
			args, err := workshopFlags(flags, test.checkOnly)
			if test.rejected {
				if err == nil {
					t.Fatal("accepted conflicting or incomplete flags")
				}
				return
			}
			plan := launchPlan{workshopArgs: args}
			if err != nil || !slices.Equal(args, test.want) || plan.workshopManagement() != test.management {
				t.Fatalf("launcher mode %q, management %t, error: %v", args, plan.workshopManagement(), err)
			}
			wantTail := append(append([]string{}, test.want...), "--", "-game-example")
			got := launchArguments(plan, "game", "log", []string{"-game-example"})
			if !slices.Equal(got[len(got)-len(wantTail):], wantTail) {
				t.Fatalf("Workshop mode must precede the game tail: %q", got)
			}
		})
	}
}

func TestWorkshopFoldersAcrossLibraries(t *testing.T) {
	base := t.TempDir()
	primary := filepath.Join(base, "Steam")
	secondary := filepath.Join(base, "Steam Library 2")
	var expected []string
	for _, library := range []string{primary, secondary} {
		folder := filepath.Join(library, "steamapps", "workshop", "content", appID)
		if err := os.MkdirAll(folder, 0o700); err != nil {
			t.Fatal(err)
		}
		canonicalFolder, err := filepath.EvalSymlinks(folder)
		if err != nil {
			t.Fatal(err)
		}
		expected = append(expected, canonicalFolder)
	}
	folders, err := workshopFoldersFor([]string{primary, secondary, primary, filepath.Join(base, "missing")})
	if err != nil || !slices.Equal(folders, expected) {
		t.Fatalf("workshop folders %q, want %q: %v", folders, expected, err)
	}
	plan := launchPlan{packageDir: "package", workshopFolders: folders}
	value := "PRESSURE_VESSEL_FILESYSTEMS_RO=package:" + strings.Join(expected, ":")
	if !slices.Contains(launchEnv(plan, "game", nil), value) {
		t.Fatalf("Workshop directories not mounted read-only: %q", launchEnv(plan, "game", nil))
	}
}

func TestWorkshopExitRequiresCommandEvidence(t *testing.T) {
	log := filepath.Join(t.TempDir(), "launcher.log")
	fixture(t, log, "WORKSHOP pending_approval\r\nAPPLICATION_EXIT=0\r\n")
	if reportedLauncherMarker(0, log, "WORKSHOP_COMMAND_STATUS=0") {
		t.Fatal("game exit should not confirm a management command")
	}
	fixture(t, log, "WORKSHOP approved\r\nWORKSHOP_COMMAND_STATUS=0\r\n")
	if !reportedLauncherMarker(0, log, "WORKSHOP_COMMAND_STATUS=0") || reportedLauncherMarker(125, log, "WORKSHOP_COMMAND_STATUS=0") {
		t.Fatal("the Workshop command requires exit code zero and its own marker")
	}
}

func TestManagerCancellationRequiresLauncherEvidence(t *testing.T) {
	log := filepath.Join(t.TempDir(), "launcher.log")
	if reportedLauncherMarker(0, log, "MOD_MANAGER_CANCELLED") {
		t.Fatal("accepted cancellation without launcher evidence")
	}
	fixture(t, log, "MOD_MANAGER_CANCELLED\r\n")
	if !reportedLauncherMarker(0, log, "MOD_MANAGER_CANCELLED") || reportedLauncherMarker(125, log, "MOD_MANAGER_CANCELLED") {
		t.Fatal("launcher cancellation must exit successfully")
	}
}

func TestStarterLanguage(t *testing.T) {
	for _, test := range []struct {
		override, all, messages, lang string
		german                        bool
	}{
		{"", "", "", "", false},
		{"", "", "", "de_DE.UTF-8", true},
		{"", "", "", "fr_FR.UTF-8", false},
		{"", "", "de-AT", "en_US", true},
		{"", "C", "de_DE", "de_DE", false},
		{"en", "de_DE", "", "", false},
		{"de", "en_US", "", "", true},
		{"auto", "", "", "de", true},
	} {
		t.Setenv("RONMODBASE_LANG", test.override)
		t.Setenv("LC_ALL", test.all)
		t.Setenv("LC_MESSAGES", test.messages)
		t.Setenv("LANG", test.lang)
		err := missingTool("123", "Proton", true)
		expected := "Proton is missing"
		if test.german {
			expected = "Proton fehlt"
		}
		if err == nil || !strings.HasPrefix(err.Error(), expected) {
			t.Errorf("language selection %+v: %v", test, err)
		}
	}

	const override = "RONMODBASE_LANG=en"
	if !slices.Contains(launchEnv(launchPlan{}, "game", []string{override}), override) {
		t.Fatal("Proton must inherit the explicit language selection")
	}
	for _, entry := range launchEnv(launchPlan{}, "game", []string{"LANG=de_DE"}) {
		if strings.HasPrefix(entry, "RONMODBASE_LANG=") {
			t.Fatal("automatic language selection must not override Proton")
		}
	}
}
