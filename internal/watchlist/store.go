package watchlist

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"sync"
)

type Item struct {
	Code string `json:"code"`
	Name string `json:"name,omitempty"`
}

type Store struct {
	path  string
	mu    sync.RWMutex
	items []Item
}

var defaultItems = []Item{
	{Code: "sh000001", Name: "上证指数"},
	{Code: "sz399001", Name: "深证成指"},
	{Code: "sz399006", Name: "创业板指"},
	{Code: "sh000688", Name: "科创50"},
	{Code: "sh510300", Name: "沪深300ETF"},
	{Code: "sh600519", Name: "贵州茅台"},
	{Code: "sz300750", Name: "宁德时代"},
	{Code: "sz000001", Name: "平安银行"},
	{Code: "sz002594", Name: "比亚迪"},
	{Code: "sh688981", Name: "中芯国际"},
}

func NewStore(path string) (*Store, error) {
	s := &Store{path: path}
	if err := s.load(); err != nil {
		return nil, err
	}
	return s, nil
}

func (s *Store) load() error {
	s.mu.Lock()
	defer s.mu.Unlock()

	data, err := os.ReadFile(s.path)
	if os.IsNotExist(err) {
		s.items = append([]Item(nil), defaultItems...)
		return s.saveLocked()
	}
	if err != nil {
		return err
	}
	var items []Item
	if err := json.Unmarshal(data, &items); err != nil || len(items) == 0 {
		s.items = append([]Item(nil), defaultItems...)
		return s.saveLocked()
	}
	s.items = items
	return nil
}

func (s *Store) saveLocked() error {
	if err := os.MkdirAll(filepath.Dir(s.path), 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(s.items, "", "  ")
	if err != nil {
		return err
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, s.path)
}

func (s *Store) List() []Item {
	s.mu.RLock()
	defer s.mu.RUnlock()
	out := make([]Item, len(s.items))
	copy(out, s.items)
	return out
}

func (s *Store) Add(code, name string) ([]Item, error) {
	code = strings.ToLower(strings.TrimSpace(code))
	if code == "" {
		return s.List(), nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for i := range s.items {
		if strings.EqualFold(s.items[i].Code, code) {
			if name != "" {
				s.items[i].Name = name
				_ = s.saveLocked()
			}
			out := make([]Item, len(s.items))
			copy(out, s.items)
			return out, nil
		}
	}
	s.items = append(s.items, Item{Code: code, Name: name})
	if err := s.saveLocked(); err != nil {
		return nil, err
	}
	out := make([]Item, len(s.items))
	copy(out, s.items)
	return out, nil
}

func (s *Store) Remove(code string) ([]Item, error) {
	code = strings.ToLower(strings.TrimSpace(code))
	s.mu.Lock()
	defer s.mu.Unlock()
	next := make([]Item, 0, len(s.items))
	for _, it := range s.items {
		if !strings.EqualFold(it.Code, code) {
			next = append(next, it)
		}
	}
	s.items = next
	if err := s.saveLocked(); err != nil {
		return nil, err
	}
	out := make([]Item, len(s.items))
	copy(out, s.items)
	return out, nil
}

func (s *Store) Reorder(codes []string) ([]Item, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	byCode := make(map[string]Item, len(s.items))
	for _, it := range s.items {
		byCode[strings.ToLower(it.Code)] = it
	}
	next := make([]Item, 0, len(s.items))
	seen := make(map[string]bool, len(s.items))
	for _, c := range codes {
		k := strings.ToLower(strings.TrimSpace(c))
		if it, ok := byCode[k]; ok && !seen[k] {
			next = append(next, it)
			seen[k] = true
		}
	}
	for _, it := range s.items {
		k := strings.ToLower(it.Code)
		if !seen[k] {
			next = append(next, it)
		}
	}
	s.items = next
	if err := s.saveLocked(); err != nil {
		return nil, err
	}
	out := make([]Item, len(s.items))
	copy(out, s.items)
	return out, nil
}
