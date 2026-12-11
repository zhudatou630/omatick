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

type dailyHotEntry struct {
	bars     protocol.Klines
	syncedAt time.Time
	usedAt   time.Time
}

const maxDailyHotEntries = 8

type Service struct {
	pool  *tdx.Pool
	codes *tdx.Codes
	store *klineStore
	dbDir string

	mu            sync.RWMutex
	entries       []StockEntry
	byCode        map[string]StockEntry
	gbbqCache     map[string]*gbbqCacheEntry
	dailyHotCache map[string]*dailyHotEntry
	ready         bool
	initErr       string

	syncLockMu sync.Mutex
	syncLocks  map[string]*sync.Mutex
}

func NewService(dbDir string) (*Service, error) {
	s := &Service{
		dbDir:         dbDir,
		byCode:        make(map[string]StockEntry),
		gbbqCache:     make(map[string]*gbbqCacheEntry),
		dailyHotCache: make(map[string]*dailyHotEntry),
		syncLocks:     make(map[string]*sync.Mutex),
	}

	store, err := openKlineStore(filepath.Join(dbDir, "kline.db"))
	if err != nil {
		return nil, fmt.Errorf("init kline store: %w", err)
	}
	s.store = store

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
		_ = store.Close()
		return nil, fmt.Errorf("connect tdx pool: %w", err)
	}
	s.pool = pool

	// Load codes synchronously from SQLite cache (or TDX server on first run)
	c, err := pool.Get()
	if err != nil {
		_ = pool.Close()
		_ = store.Close()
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
		_ = pool.Close()
		_ = store.Close()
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
	if s.store != nil {
		_ = s.store.Close()
	}
}

func (s *Service) symbolLock(code string) *sync.Mutex {
	s.syncLockMu.Lock()
	defer s.syncLockMu.Unlock()
	m, ok := s.syncLocks[code]
	if !ok {
		m = &sync.Mutex{}
		s.syncLocks[code] = m
	}
	return m
}

func (s *Service) getDailyHot(code string) (protocol.Klines, time.Time, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	ent, ok := s.dailyHotCache[code]
	if !ok {
		return nil, time.Time{}, false
	}
	ent.usedAt = time.Now()
	return ent.bars, ent.syncedAt, true
}

func (s *Service) setDailyHot(code string, bars protocol.Klines, syncedAt time.Time) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, exists := s.dailyHotCache[code]; !exists && len(s.dailyHotCache) >= maxDailyHotEntries {
		var oldestKey string
		var oldestTime time.Time
		for k, v := range s.dailyHotCache {
			if oldestKey == "" || v.usedAt.Before(oldestTime) {
				oldestKey = k
				oldestTime = v.usedAt
			}
		}
		if oldestKey != "" {
			delete(s.dailyHotCache, oldestKey)
		}
	}
	s.dailyHotCache[code] = &dailyHotEntry{
		bars:     bars,
		syncedAt: syncedAt,
		usedAt:   time.Now(),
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

// latestWeekdayAt returns the most recent Mon-Fri timestamp at hh:mm CST that is <= now.
func latestWeekdayAt(now time.Time, hh, mm int) time.Time {
	t := now.In(cstZone)
	cand := time.Date(t.Year(), t.Month(), t.Day(), hh, mm, 0, 0, cstZone)
	if t.Weekday() != time.Saturday && t.Weekday() != time.Sunday && !t.Before(cand) {
		return cand
	}
	// Step back to previous weekday
	for {
		cand = cand.AddDate(0, 0, -1)
		if cand.Weekday() != time.Saturday && cand.Weekday() != time.Sunday {
			return cand
		}
	}
}

func isGbbqFresh(fetchedAt, now time.Time) bool {
	if fetchedAt.IsZero() {
		return false
	}
	return !fetchedAt.Before(latestWeekdayAt(now, 9, 0))
}

func supportsAdjust(code string) bool {
	return protocol.IsStock(code) || protocol.IsETF(code)
}

// getGbbq fetches and caches Gbbq records (XRXD + Split + Equity) for a stock or ETF.
// Checks memory -> SQLite -> TDX, falling back to cached SQLite data on transient TDX errors.
func (s *Service) getGbbq(code string, forceRefresh bool) ([]*protocol.Gbbq, error) {
	if !supportsAdjust(code) {
		return nil, nil
	}
	now := time.Now()

	var fallback []*protocol.Gbbq
	var hasFallback bool

	if !forceRefresh {
		s.mu.RLock()
		ent, ok := s.gbbqCache[code]
		s.mu.RUnlock()
		if ok {
			if isGbbqFresh(ent.fetchedAt, now) {
				return ent.list, nil
			}
			fallback = ent.list
			hasFallback = true
		} else if s.store != nil {
			if list, syncedAt, found, err := s.store.loadGbbq(code); err == nil && found {
				if isGbbqFresh(syncedAt, now) {
					s.mu.Lock()
					s.gbbqCache[code] = &gbbqCacheEntry{list: list, fetchedAt: syncedAt}
					s.mu.Unlock()
					return list, nil
				}
				fallback = list
				hasFallback = true
			}
		}
	}

	var resp *protocol.GbbqResp
	err := s.pool.Do(func(c *tdx.Client) error {
		var e error
		resp, e = c.GetGbbq(code)
		return e
	})
	if err != nil {
		if hasFallback && !forceRefresh {
			return fallback, nil
		}
		return nil, err
	}

	list := resp.List
	sort.Slice(list, func(i, j int) bool {
		return list[i].Time.Before(list[j].Time)
	})

	fetchedAt := time.Now()
	if s.store != nil {
		_ = s.store.saveGbbq(code, list, fetchedAt)
	}
	s.mu.Lock()
	s.gbbqCache[code] = &gbbqCacheEntry{
		list:      list,
		fetchedAt: fetchedAt,
	}
	s.mu.Unlock()
	return list, nil
}

func (s *Service) getLatestFloatShares(code string) int64 {
	list, err := s.getGbbq(code, false)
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
