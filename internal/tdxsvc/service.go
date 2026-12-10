package tdxsvc

import (
	"context"
	"fmt"
	"net"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
	"unicode"

	"github.com/injoyai/ios"
	"github.com/injoyai/tdx"
	"github.com/injoyai/tdx/lib/xorms"
	"github.com/injoyai/tdx/protocol"
	"github.com/mozillazg/go-pinyin"
)

type StockEntry struct {
	FullCode string `json:"code"`
	Number   string `json:"number"`
	Exchange string `json:"exchange"`
	Name     string `json:"name"`
	Pinyin   string `json:"pinyin"`
	Kind     string `json:"kind"` // stock, index, etf, bond
	Decimal  int8   `json:"decimal"`
}

type gbbqCacheEntry struct {
	list      []*protocol.Gbbq
	fetchedAt time.Time
}

type Service struct {
	pool      *tdx.Pool
	codes     *tdx.Codes
	dbDir     string

	mu        sync.RWMutex
	entries   []StockEntry
	byCode    map[string]StockEntry
	gbbqCache map[string]*gbbqCacheEntry
	ready     bool
	initErr   string
}

func NewService(dbDir string) (*Service, error) {
	s := &Service{
		dbDir:     dbDir,
		byCode:    make(map[string]StockEntry),
		gbbqCache: make(map[string]*gbbqCacheEntry),
	}

	dial := newFastDirectDial(tdx.Hosts, 3*time.Second)
	pool, err := tdx.NewPool(func() (*tdx.Client, error) {
		c, err := tdx.DialWith(dial, tdx.WithRedial(true), tdx.WithDebug(false), tdx.WithLevel(tdx.LevelError))
		if err != nil {
			return nil, err
		}
		c.SetTimeout(8 * time.Second)
		return c, nil
	}, 3)
	if err != nil {
		return nil, fmt.Errorf("connect tdx pool: %w", err)
	}
	s.pool = pool

	// Load codes synchronously from SQLite cache (or TDX server on first run)
	c, err := pool.Get()
	if err != nil {
		return nil, err
	}
	codesPath := filepath.Join(dbDir, "codes.db")
	codes, err := tdx.NewCodes(
		tdx.WithCodesClient(c),
		tdx.WithCodesDialDB(func() (*xorms.Engine, error) {
			return xorms.NewSqlite(codesPath)
		}),
	)
	pool.Put(c)
	if err != nil {
		s.initErr = err.Error()
		return s, fmt.Errorf("init codes: %w", err)
	}
	s.codes = codes
	tdx.DefaultCodes = codes
	s.rebuildIndex()
	s.ready = true

	return s, nil
}

func (s *Service) Close() {
	if s.pool != nil {
		_ = s.pool.Close()
	}
}

func (s *Service) Ready() (bool, int, string) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.ready, len(s.entries), s.initErr
}

// newFastDirectDial dials TDX TCP endpoints directly via net.DialTimeout,
// completely bypassing any HTTP/ALL_PROXY environment variables.
func newFastDirectDial(hosts []string, timeout time.Duration) ios.DialFunc {
	if len(hosts) == 0 {
		hosts = tdx.Hosts
	}
	var mu sync.Mutex
	startIdx := 0

	return func(ctx context.Context) (ios.ReadWriteCloser, string, error) {
		mu.Lock()
		offset := startIdx
		startIdx = (startIdx + 1) % len(hosts)
		mu.Unlock()

		var lastErr error
		dialer := &net.Dialer{Timeout: timeout}
		for i := 0; i < len(hosts); i++ {
			select {
			case <-ctx.Done():
				return nil, "", ctx.Err()
			default:
			}
			addr := hosts[(offset+i)%len(hosts)]
			if !strings.Contains(addr, ":") {
				addr += ":7709"
			}
			conn, err := dialer.DialContext(ctx, "tcp", addr)
			if err == nil {
				return conn, addr, nil
			}
			lastErr = err
		}
		if lastErr == nil {
			lastErr = fmt.Errorf("no tdx hosts available")
		}
		return nil, "", lastErr
	}
}

func (s *Service) rebuildIndex() {
	if s.codes == nil {
		return
	}
	pyArgs := pinyin.NewArgs()
	pyArgs.Style = pinyin.FirstLetter

	entries := make([]StockEntry, 0, 8000)
	byCode := make(map[string]StockEntry, 8000)

	for fullCode, m := range s.codes.Iter() {
		if m == nil {
			continue
		}
		fc := strings.ToLower(fullCode)
		kind := classifyCode(fc)
		if kind == "" {
			continue
		}
		name := strings.TrimSpace(m.Name)
		if name == "" {
			continue
		}
		entry := StockEntry{
			FullCode: fc,
			Number:   m.Code,
			Exchange: strings.ToLower(m.Exchange),
			Name:     name,
			Pinyin:   toPinyinInitials(name, pyArgs),
			Kind:     kind,
			Decimal:  m.Decimal,
		}
		entries = append(entries, entry)
		byCode[fc] = entry
	}

	sort.Slice(entries, func(i, j int) bool {
		if entries[i].Kind != entries[j].Kind {
			return kindOrder(entries[i].Kind) < kindOrder(entries[j].Kind)
		}
		return entries[i].FullCode < entries[j].FullCode
	})

	s.mu.Lock()
	s.entries = entries
	s.byCode = byCode
	s.mu.Unlock()
}

func classifyCode(fullCode string) string {
	switch {
	case protocol.IsStock(fullCode):
		return "stock"
	case protocol.IsIndex(fullCode):
		return "index"
	case protocol.IsETF(fullCode):
		return "etf"
	case protocol.IsConvertibleBond(fullCode):
		return "bond"
	default:
		return ""
	}
}

func kindOrder(kind string) int {
	switch kind {
	case "stock":
		return 0
	case "index":
		return 1
	case "etf":
		return 2
	case "bond":
		return 3
	default:
		return 4
	}
}

func toPinyinInitials(name string, args pinyin.Args) string {
	var b strings.Builder
	for _, r := range name {
		if r < 128 {
			if unicode.IsLetter(r) || unicode.IsDigit(r) {
				b.WriteRune(unicode.ToLower(r))
			}
			continue
		}
		py := pinyin.SinglePinyin(r, args)
		if len(py) > 0 && len(py[0]) > 0 {
			b.WriteByte(py[0][0])
		}
	}
	return strings.ToLower(b.String())
}

// NormalizeCode resolves a user input like "600519", "sh600519", "000001.SZ" to a canonical full code.
func (s *Service) NormalizeCode(raw string) (string, error) {
	raw = strings.TrimSpace(raw)
	if raw == "" {
		return "", fmt.Errorf("empty code")
	}
	lower := strings.ToLower(raw)
	s.mu.RLock()
	if _, ok := s.byCode[lower]; ok {
		s.mu.RUnlock()
		return lower, nil
	}
	s.mu.RUnlock()

	ex, num, err := protocol.DecodeCode(raw)
	if err != nil {
		return "", err
	}
	return strings.ToLower(ex.String() + num), nil
}

func (s *Service) Lookup(code string) (StockEntry, bool) {
	fc, err := s.NormalizeCode(code)
	if err != nil {
		fc = strings.ToLower(strings.TrimSpace(code))
	}
	s.mu.RLock()
	defer s.mu.RUnlock()
	e, ok := s.byCode[fc]
	if ok {
		return e, true
	}
	if s.codes != nil {
		if m := s.codes.Get(fc); m != nil {
			return StockEntry{
				FullCode: fc,
				Number:   m.Code,
				Exchange: strings.ToLower(m.Exchange),
				Name:     strings.TrimSpace(m.Name),
				Kind:     classifyCode(fc),
				Decimal:  m.Decimal,
			}, true
		}
	}
	return StockEntry{FullCode: fc, Number: strings.TrimPrefix(strings.TrimPrefix(strings.TrimPrefix(fc, "sh"), "sz"), "bj")}, false
}

// Search performs fuzzy matching by code, name, or pinyin initials.
func (s *Service) Search(query string, limit int) []StockEntry {
	q := strings.ToLower(strings.TrimSpace(query))
	if limit <= 0 || limit > 50 {
		limit = 20
	}

	s.mu.RLock()
	entries := s.entries
	s.mu.RUnlock()

	if q == "" {
		defaults := []string{
			"sh000001", "sz399001", "sz399006", "sh000300", "sh000688",
			"sh510300", "sh600519", "sz300750", "sz000001", "sz002594",
			"sh601318", "sh600036", "sh688981", "sz000858", "sh601899",
		}
		res := make([]StockEntry, 0, len(defaults))
		s.mu.RLock()
		for _, code := range defaults {
			if e, ok := s.byCode[code]; ok {
				res = append(res, e)
			}
		}
		s.mu.RUnlock()
		if len(res) > limit {
			res = res[:limit]
		}
		return res
	}

	type scored struct {
		entry StockEntry
		score int
	}
	matches := make([]scored, 0, 64)

	for _, e := range entries {
		sc := scoreEntry(e, q)
		if sc > 0 {
			matches = append(matches, scored{entry: e, score: sc})
		}
	}

	sort.Slice(matches, func(i, j int) bool {
		if matches[i].score != matches[j].score {
			return matches[i].score > matches[j].score
		}
		if matches[i].entry.Kind != matches[j].entry.Kind {
			return kindOrder(matches[i].entry.Kind) < kindOrder(matches[j].entry.Kind)
		}
		return matches[i].entry.FullCode < matches[j].entry.FullCode
	})

	if len(matches) > limit {
		matches = matches[:limit]
	}
	out := make([]StockEntry, len(matches))
	for i, m := range matches {
		out[i] = m.entry
	}
	return out
}

func scoreEntry(e StockEntry, q string) int {
	nameLower := strings.ToLower(e.Name)
	switch {
	case e.FullCode == q || e.Number == q:
		return 1000
	case nameLower == q:
		return 950
	case e.Pinyin == q:
		return 900
	case strings.HasPrefix(e.Number, q):
		return 800 - len(e.Number)
	case strings.HasPrefix(e.FullCode, q):
		return 780
	case strings.HasPrefix(nameLower, q):
		return 750
	case strings.HasPrefix(e.Pinyin, q):
		return 720
	case strings.Contains(e.Number, q):
		return 550
	case strings.Contains(nameLower, q):
		return 520
	case strings.Contains(e.Pinyin, q):
		return 500
	case isSubsequence(q, e.Pinyin):
		return 350
	case isSubsequence(q, nameLower):
		return 320
	default:
		return 0
	}
}

func isSubsequence(q, target string) bool {
	if len(q) < 2 || len(q) > len(target) {
		return false
	}
	qr := []rune(q)
	qi := 0
	for _, r := range target {
		if r == qr[qi] {
			qi++
			if qi == len(qr) {
				return true
			}
		}
	}
	return false
}

// getGbbq fetches and caches Gbbq records (XRXD + Equity) for a single stock.
func (s *Service) getGbbq(code string) ([]*protocol.Gbbq, error) {
	if !protocol.IsStock(code) {
		return nil, nil
	}
	s.mu.RLock()
	if ent, ok := s.gbbqCache[code]; ok && time.Since(ent.fetchedAt) < 6*time.Hour {
		s.mu.RUnlock()
		return ent.list, nil
	}
	s.mu.RUnlock()

	var resp *protocol.GbbqResp
	err := s.pool.Do(func(c *tdx.Client) error {
		var e error
		resp, e = c.GetGbbq(code)
		return e
	})
	if err != nil {
		return nil, err
	}

	list := resp.List
	sort.Slice(list, func(i, j int) bool {
		return list[i].Time.Before(list[j].Time)
	})

	s.mu.Lock()
	s.gbbqCache[code] = &gbbqCacheEntry{
		list:      list,
		fetchedAt: time.Now(),
	}
	s.mu.Unlock()
	return list, nil
}

func (s *Service) getLatestFloatShares(code string) int64 {
	list, err := s.getGbbq(code)
	if err != nil || len(list) == 0 {
		return 0
	}
	now := time.Now()
	for i := len(list) - 1; i >= 0; i-- {
		v := list[i]
		if v.IsEquity() && !v.Time.After(now.Add(24*time.Hour)) {
			eq := v.Equity()
			if eq != nil && eq.Float > 0 {
				return eq.Float
			}
		}
	}
	return 0
}
