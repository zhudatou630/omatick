package drawings

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"sync"
)

// Store persists per-symbol chart drawings as a JSON map on disk.
type Store struct {
	path string
	mu   sync.RWMutex
	byID map[string][]json.RawMessage
}

func NewStore(path string) (*Store, error) {
	s := &Store{
		path: path,
		byID: make(map[string][]json.RawMessage),
	}
	if err := s.load(); err != nil {
		return nil, err
	}
	return s, nil
}

func normalizeKey(code string) string {
	return strings.ToLower(strings.TrimSpace(code))
}

func (s *Store) load() error {
	s.mu.Lock()
	defer s.mu.Unlock()

	data, err := os.ReadFile(s.path)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return err
	}
	var raw map[string][]json.RawMessage
	if err := json.Unmarshal(data, &raw); err != nil {
		// Corrupted file: start fresh rather than crashing startup.
		s.byID = make(map[string][]json.RawMessage)
		return nil
	}
	s.byID = make(map[string][]json.RawMessage, len(raw))
	for k, v := range raw {
		nk := normalizeKey(k)
		if nk != "" && len(v) > 0 {
			s.byID[nk] = v
		}
	}
	return nil
}

func (s *Store) saveLocked() error {
	if err := os.MkdirAll(filepath.Dir(s.path), 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(s.byID, "", "  ")
	if err != nil {
		return err
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, s.path)
}

func (s *Store) Get(code string) []json.RawMessage {
	key := normalizeKey(code)
	s.mu.RLock()
	defer s.mu.RUnlock()
	src := s.byID[key]
	if len(src) == 0 {
		return []json.RawMessage{}
	}
	out := make([]json.RawMessage, len(src))
	copy(out, src)
	return out
}

func (s *Store) Set(code string, items []json.RawMessage) error {
	key := normalizeKey(code)
	if key == "" {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if len(items) == 0 {
		delete(s.byID, key)
	} else {
		cp := make([]json.RawMessage, len(items))
		copy(cp, items)
		s.byID[key] = cp
	}
	return s.saveLocked()
}
