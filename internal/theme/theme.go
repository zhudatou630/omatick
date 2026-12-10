package theme

import (
	"crypto/sha256"
	"encoding/hex"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/pelletier/go-toml/v2"
)

type Colors struct {
	Mode              string `json:"mode" toml:"mode"`
	IsLight           bool   `json:"isLight"`
	Background        string `json:"background" toml:"background"`
	DarkBackground    string `json:"darkBackground" toml:"dark_background"`
	DarkerBackground  string `json:"darkerBackground" toml:"darker_background"`
	LighterBackground string `json:"lighterBackground" toml:"lighter_background"`
	Foreground        string `json:"foreground" toml:"foreground"`
	DarkForeground    string `json:"darkForeground" toml:"dark_foreground"`
	LightForeground   string `json:"lightForeground" toml:"light_foreground"`
	BrightForeground  string `json:"brightForeground" toml:"bright_foreground"`
	Accent            string `json:"accent" toml:"accent"`
	Selection         string `json:"selection" toml:"selection"`
	Muted             string `json:"muted" toml:"muted"`
	Border            string `json:"border"`
	Red               string `json:"red" toml:"red"`
	Green             string `json:"green" toml:"green"`
	Yellow            string `json:"yellow" toml:"yellow"`
	Orange            string `json:"orange" toml:"orange"`
	Blue              string `json:"blue" toml:"blue"`
	Cyan              string `json:"cyan" toml:"cyan"`
	Magenta           string `json:"magenta" toml:"magenta"`
	Hash              string `json:"hash"`
}

func defaultDark() Colors {
	return Colors{
		Mode:              "dark",
		IsLight:           false,
		Background:        "#1E1E1E",
		DarkBackground:    "#191919",
		DarkerBackground:  "#141414",
		LighterBackground: "#2C2C2E",
		Foreground:        "#E5E5E7",
		DarkForeground:    "#636366",
		LightForeground:   "#C7C7CC",
		BrightForeground:  "#FFFFFF",
		Accent:            "#0A84FF",
		Selection:         "#3F3F42",
		Muted:             "#7C7C82",
		Border:            "#323236",
		Red:               "#FF453A",
		Green:             "#32D74B",
		Yellow:            "#FFD60A",
		Orange:            "#FF9F0A",
		Blue:              "#0A84FF",
		Cyan:              "#64D2FF",
		Magenta:           "#BF5AF2",
	}
}

type rawColors struct {
	Mode              string `toml:"mode"`
	Accent            string `toml:"accent"`
	Selection         string `toml:"selection"`
	Muted             string `toml:"muted"`
	Background        string `toml:"background"`
	DarkBackground    string `toml:"dark_background"`
	DarkerBackground  string `toml:"darker_background"`
	LighterBackground string `toml:"lighter_background"`
	Foreground        string `toml:"foreground"`
	DarkForeground    string `toml:"dark_foreground"`
	LightForeground   string `toml:"light_foreground"`
	BrightForeground  string `toml:"bright_foreground"`
	Red               string `toml:"red"`
	Yellow            string `toml:"yellow"`
	Orange            string `toml:"orange"`
	Green             string `toml:"green"`
	Cyan              string `toml:"cyan"`
	Blue              string `toml:"blue"`
	Magenta           string `toml:"magenta"`
	Color0            string `toml:"color0"`
	Color1            string `toml:"color1"`
	Color2            string `toml:"color2"`
	Color3            string `toml:"color3"`
	Color4            string `toml:"color4"`
	Color5            string `toml:"color5"`
	Color6            string `toml:"color6"`
	Color7            string `toml:"color7"`
	Color8            string `toml:"color8"`
}

func Load(themeDir string) Colors {
	c := defaultDark()
	colorsPath := filepath.Join(themeDir, "colors.toml")
	data, err := os.ReadFile(colorsPath)
	if err != nil {
		c.Hash = "default"
		return c
	}

	var raw rawColors
	if err := toml.Unmarshal(data, &raw); err != nil {
		c.Hash = "default"
		return c
	}

	pick := func(vals ...string) string {
		for _, v := range vals {
			v = strings.TrimSpace(v)
			if v != "" {
				return v
			}
		}
		return ""
	}

	if v := pick(raw.Background, raw.Color0); v != "" {
		c.Background = v
	}
	if v := pick(raw.Foreground, raw.Color7); v != "" {
		c.Foreground = v
	}
	if v := pick(raw.DarkBackground); v != "" {
		c.DarkBackground = v
	} else {
		c.DarkBackground = c.Background
	}
	if v := pick(raw.DarkerBackground); v != "" {
		c.DarkerBackground = v
	} else {
		c.DarkerBackground = c.DarkBackground
	}
	if v := pick(raw.LighterBackground); v != "" {
		c.LighterBackground = v
	} else {
		c.LighterBackground = c.Background
	}
	if v := pick(raw.DarkForeground, raw.Muted, raw.Color8); v != "" {
		c.DarkForeground = v
	}
	if v := pick(raw.LightForeground, raw.Foreground); v != "" {
		c.LightForeground = v
	}
	if v := pick(raw.BrightForeground, raw.Foreground); v != "" {
		c.BrightForeground = v
	}
	if v := pick(raw.Accent, raw.Blue, raw.Color4); v != "" {
		c.Accent = v
	}
	if v := pick(raw.Selection, raw.LighterBackground); v != "" {
		c.Selection = v
	}
	if v := pick(raw.Muted, raw.Color8, raw.DarkForeground); v != "" {
		c.Muted = v
	}
	if v := pick(raw.Red, raw.Color1); v != "" {
		c.Red = v
	}
	if v := pick(raw.Green, raw.Color2); v != "" {
		c.Green = v
	}
	if v := pick(raw.Yellow, raw.Color3); v != "" {
		c.Yellow = v
	}
	if v := pick(raw.Orange, raw.Yellow, raw.Color3); v != "" {
		c.Orange = v
	}
	if v := pick(raw.Blue, raw.Color4); v != "" {
		c.Blue = v
	}
	if v := pick(raw.Magenta, raw.Color5); v != "" {
		c.Magenta = v
	}
	if v := pick(raw.Cyan, raw.Color6); v != "" {
		c.Cyan = v
	}

	// Determine light vs dark: check light.mode file, mode = "light", then background luminance
	_, lightFileErr := os.Stat(filepath.Join(themeDir, "light.mode"))
	isLight := lightFileErr == nil || strings.EqualFold(strings.TrimSpace(raw.Mode), "light")
	if !isLight && strings.TrimSpace(raw.Mode) == "" {
		isLight = isLightHex(c.Background)
	}
	c.IsLight = isLight
	if isLight {
		c.Mode = "light"
		c.Border = pick(raw.Selection, raw.Muted, "#D4D2C8")
	} else {
		c.Mode = "dark"
		c.Border = pick(raw.Selection, raw.LighterBackground, "#323236")
	}

	h := sha256.New()
	h.Write(data)
	if isLight {
		h.Write([]byte("light"))
	} else {
		h.Write([]byte("dark"))
	}
	c.Hash = hex.EncodeToString(h.Sum(nil))[:12]
	return c
}

func isLightHex(hexStr string) bool {
	s := strings.TrimPrefix(strings.TrimSpace(hexStr), "#")
	if len(s) != 6 {
		return false
	}
	r, err1 := strconv.ParseInt(s[0:2], 16, 64)
	g, err2 := strconv.ParseInt(s[2:4], 16, 64)
	b, err3 := strconv.ParseInt(s[4:6], 16, 64)
	if err1 != nil || err2 != nil || err3 != nil {
		return false
	}
	lum := 0.299*float64(r) + 0.587*float64(g) + 0.114*float64(b)
	return lum > 140
}

type Watcher struct {
	themeDir string
	mu       sync.RWMutex
	current  Colors
	subs     map[chan Colors]struct{}
	stopCh   chan struct{}
}

func NewWatcher(themeDir string) *Watcher {
	w := &Watcher{
		themeDir: themeDir,
		current:  Load(themeDir),
		subs:     make(map[chan Colors]struct{}),
		stopCh:   make(chan struct{}),
	}
	go w.loop()
	return w
}

func (w *Watcher) Current() Colors {
	w.mu.RLock()
	defer w.mu.RUnlock()
	return w.current
}

func (w *Watcher) Subscribe() (<-chan Colors, func()) {
	ch := make(chan Colors, 4)
	w.mu.Lock()
	w.subs[ch] = struct{}{}
	w.mu.Unlock()
	unsub := func() {
		w.mu.Lock()
		delete(w.subs, ch)
		w.mu.Unlock()
	}
	return ch, unsub
}

func (w *Watcher) Close() {
	select {
	case <-w.stopCh:
	default:
		close(w.stopCh)
	}
}

func (w *Watcher) loop() {
	ticker := time.NewTicker(1500 * time.Millisecond)
	defer ticker.Stop()
	for {
		select {
		case <-w.stopCh:
			return
		case <-ticker.C:
			next := Load(w.themeDir)
			w.mu.Lock()
			changed := next.Hash != w.current.Hash
			if changed {
				w.current = next
				for ch := range w.subs {
					select {
					case ch <- next:
					default:
					}
				}
			}
			w.mu.Unlock()
		}
	}
}
