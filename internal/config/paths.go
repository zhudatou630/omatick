package config

import (
	"os"
	"path/filepath"
)

const AppName = "omatick"

func HomeDir() string {
	h, err := os.UserHomeDir()
	if err != nil {
		return os.Getenv("HOME")
	}
	return h
}

func DataDir() string {
	if xdg := os.Getenv("XDG_DATA_HOME"); xdg != "" {
		return filepath.Join(xdg, AppName)
	}
	return filepath.Join(HomeDir(), ".local", "share", AppName)
}

func DBDir() string {
	return filepath.Join(DataDir(), "db")
}

func WatchlistPath() string {
	return filepath.Join(DataDir(), "watchlist.json")
}

func DrawingsPath() string {
	return filepath.Join(DataDir(), "drawings.json")
}

func ChromeProfileDir() string {
	return filepath.Join(DataDir(), "chrome-profile")
}

func OmarchyThemeDir() string {
	if xdg := os.Getenv("XDG_STATE_HOME"); xdg != "" {
		return filepath.Join(xdg, "omarchy", "current", "theme")
	}
	return filepath.Join(HomeDir(), ".local", "state", "omarchy", "current", "theme")
}

func FontconfigPath() string {
	if xdg := os.Getenv("XDG_CONFIG_HOME"); xdg != "" {
		return filepath.Join(xdg, "fontconfig", "omatick-fonts.conf")
	}
	return filepath.Join(HomeDir(), ".config", "fontconfig", "omatick-fonts.conf")
}

func EnsureDirs() error {
	for _, dir := range []string{DataDir(), DBDir(), ChromeProfileDir()} {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			return err
		}
	}
	return nil
}
