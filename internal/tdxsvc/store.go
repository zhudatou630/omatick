package tdxsvc

import (
	"database/sql"
	"encoding/json"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	_ "github.com/glebarez/go-sqlite"
	"github.com/injoyai/tdx/protocol"
)

const klineSchemaVersion = 1

type klineStore struct {
	db *sql.DB
}

type storedGbbq struct {
	Code     string  `json:"code"`
	Date     string  `json:"date"`
	Category int     `json:"category"`
	C1       float64 `json:"c1"`
	C2       float64 `json:"c2"`
	C3       float64 `json:"c3"`
	C4       float64 `json:"c4"`
}

func openKlineStore(dbPath string) (*klineStore, error) {
	if err := os.MkdirAll(filepath.Dir(dbPath), 0o755); err != nil {
		return nil, fmt.Errorf("mkdir kline db dir: %w", err)
	}

	dsn := fmt.Sprintf(
		"file:%s?_pragma=journal_mode(WAL)&_pragma=synchronous(NORMAL)&_pragma=busy_timeout(5000)",
		(&url.URL{Path: filepath.ToSlash(dbPath)}).EscapedPath(),
	)
	db, err := sql.Open("sqlite", dsn)
	if err != nil {
		return nil, fmt.Errorf("open kline sqlite: %w", err)
	}
	db.SetMaxOpenConns(1)
	db.SetMaxIdleConns(1)

	s := &klineStore{db: db}
	if err := s.initSchema(); err != nil {
		_ = db.Close()
		return nil, err
	}
	return s, nil
}

func (s *klineStore) Close() error {
	if s == nil || s.db == nil {
		return nil
	}
	return s.db.Close()
}

func (s *klineStore) initSchema() error {
	var ver int
	if err := s.db.QueryRow("PRAGMA user_version").Scan(&ver); err != nil {
		return fmt.Errorf("read user_version: %w", err)
	}
	if ver != klineSchemaVersion {
		// Cache database: drop and recreate cleanly on schema mismatch
		tx, err := s.db.Begin()
		if err != nil {
			return fmt.Errorf("begin schema reset: %w", err)
		}
		stmts := []string{
			`DROP TABLE IF EXISTS daily_klines`,
			`DROP TABLE IF EXISTS daily_meta`,
			`DROP TABLE IF EXISTS gbbq_cache`,
			`CREATE TABLE daily_klines (
				code     TEXT    NOT NULL,
				date     TEXT    NOT NULL,
				last_p   INTEGER NOT NULL,
				open_p   INTEGER NOT NULL,
				high_p   INTEGER NOT NULL,
				low_p    INTEGER NOT NULL,
				close_p  INTEGER NOT NULL,
				volume   INTEGER NOT NULL,
				amount_p INTEGER NOT NULL,
				PRIMARY KEY (code, date)
			) WITHOUT ROWID`,
			`CREATE TABLE daily_meta (
				code      TEXT    PRIMARY KEY,
				synced_at INTEGER NOT NULL
			) WITHOUT ROWID`,
			`CREATE TABLE gbbq_cache (
				code      TEXT    PRIMARY KEY,
				synced_at INTEGER NOT NULL,
				payload   TEXT    NOT NULL
			) WITHOUT ROWID`,
			fmt.Sprintf(`PRAGMA user_version = %d`, klineSchemaVersion),
		}
		for _, stmt := range stmts {
			if _, err := tx.Exec(stmt); err != nil {
				_ = tx.Rollback()
				return fmt.Errorf("init kline schema: %w", err)
			}
		}
		if err := tx.Commit(); err != nil {
			return fmt.Errorf("commit kline schema: %w", err)
		}
	}
	return nil
}

func (s *klineStore) getDailyMeta(code string) (syncedAt time.Time, maxDate string, ok bool, err error) {
	var ts int64
	err = s.db.QueryRow(`SELECT synced_at FROM daily_meta WHERE code = ?`, code).Scan(&ts)
	if err == sql.ErrNoRows {
		return time.Time{}, "", false, nil
	}
	if err != nil {
		return time.Time{}, "", false, err
	}
	var maxNull sql.NullString
	if err := s.db.QueryRow(`SELECT MAX(date) FROM daily_klines WHERE code = ?`, code).Scan(&maxNull); err != nil {
		return time.Time{}, "", false, err
	}
	if !maxNull.Valid || maxNull.String == "" {
		return time.Time{}, "", false, nil
	}
	return time.Unix(ts, 0), maxNull.String, true, nil
}

func (s *klineStore) loadDailyKlines(code string) (protocol.Klines, error) {
	rows, err := s.db.Query(`
		SELECT date, last_p, open_p, high_p, low_p, close_p, volume, amount_p
		FROM daily_klines
		WHERE code = ?
		ORDER BY date ASC
	`, code)
	if err != nil {
		return nil, err
	}
	defer rows.Close()

	out := make(protocol.Klines, 0, 1024)
	for rows.Next() {
		var (
			dateStr string
			lastP   int64
			openP   int64
			highP   int64
			lowP    int64
			closeP  int64
			volume  int64
			amountP int64
		)
		if err := rows.Scan(&dateStr, &lastP, &openP, &highP, &lowP, &closeP, &volume, &amountP); err != nil {
			return nil, err
		}
		t, ok := parseTDXDateLocal(dateStr)
		if !ok {
			continue
		}
		out = append(out, &protocol.Kline{
			Time:   t,
			Last:   protocol.Price(lastP),
			Open:   protocol.Price(openP),
			High:   protocol.Price(highP),
			Low:    protocol.Price(lowP),
			Close:  protocol.Price(closeP),
			Volume: volume,
			Amount: protocol.Price(amountP),
		})
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	stitchKlineLast(out)
	return out, nil
}

// saveDailyKlines persists finished daily bars and updates daily_meta atomically.
// When replaceAll is false (incremental catch-up), bars may be empty (e.g. holiday) and
// only synced_at is updated if the symbol already had cached history.
func (s *klineStore) saveDailyKlines(code string, bars protocol.Klines, syncedAt time.Time, replaceAll bool) error {
	if replaceAll && len(bars) == 0 {
		// Never cache an empty full sync as valid metadata
		return nil
	}
	tx, err := s.db.Begin()
	if err != nil {
		return err
	}
	if replaceAll {
		if _, err := tx.Exec(`DELETE FROM daily_klines WHERE code = ?`, code); err != nil {
			_ = tx.Rollback()
			return err
		}
	}
	if len(bars) > 0 {
		stmt, err := tx.Prepare(`
			INSERT INTO daily_klines (code, date, last_p, open_p, high_p, low_p, close_p, volume, amount_p)
			VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
			ON CONFLICT(code, date) DO UPDATE SET
				last_p   = excluded.last_p,
				open_p   = excluded.open_p,
				high_p   = excluded.high_p,
				low_p    = excluded.low_p,
				close_p  = excluded.close_p,
				volume   = excluded.volume,
				amount_p = excluded.amount_p
		`)
		if err != nil {
			_ = tx.Rollback()
			return err
		}
		for _, k := range bars {
			if k == nil {
				continue
			}
			dateStr := k.Time.Format("2006-01-02")
			if _, err := stmt.Exec(
				code,
				dateStr,
				int64(k.Last),
				int64(k.Open),
				int64(k.High),
				int64(k.Low),
				int64(k.Close),
				k.Volume,
				int64(k.Amount),
			); err != nil {
				_ = stmt.Close()
				_ = tx.Rollback()
				return err
			}
		}
		if err := stmt.Close(); err != nil {
			_ = tx.Rollback()
			return err
		}
	}

	if _, err := tx.Exec(`
		INSERT INTO daily_meta (code, synced_at) VALUES (?, ?)
		ON CONFLICT(code) DO UPDATE SET synced_at = excluded.synced_at
	`, code, syncedAt.Unix()); err != nil {
		_ = tx.Rollback()
		return err
	}

	return tx.Commit()
}

func (s *klineStore) loadGbbq(code string) ([]*protocol.Gbbq, time.Time, bool, error) {
	var (
		ts      int64
		payload string
	)
	err := s.db.QueryRow(`SELECT synced_at, payload FROM gbbq_cache WHERE code = ?`, code).Scan(&ts, &payload)
	if err == sql.ErrNoRows {
		return nil, time.Time{}, false, nil
	}
	if err != nil {
		return nil, time.Time{}, false, err
	}
	var rows []storedGbbq
	if err := json.Unmarshal([]byte(payload), &rows); err != nil {
		return nil, time.Time{}, false, err
	}
	out := make([]*protocol.Gbbq, 0, len(rows))
	for _, r := range rows {
		t, ok := parseTDXDateLocal(r.Date)
		if !ok {
			continue
		}
		out = append(out, &protocol.Gbbq{
			Code:     r.Code,
			Time:     t,
			Category: r.Category,
			C1:       r.C1,
			C2:       r.C2,
			C3:       r.C3,
			C4:       r.C4,
		})
	}
	return out, time.Unix(ts, 0), true, nil
}

func (s *klineStore) saveGbbq(code string, list []*protocol.Gbbq, syncedAt time.Time) error {
	rows := make([]storedGbbq, 0, len(list))
	for _, g := range list {
		if g == nil {
			continue
		}
		rows = append(rows, storedGbbq{
			Code:     g.Code,
			Date:     g.Time.Format("2006-01-02"),
			Category: g.Category,
			C1:       g.C1,
			C2:       g.C2,
			C3:       g.C3,
			C4:       g.C4,
		})
	}
	payload, err := json.Marshal(rows)
	if err != nil {
		return err
	}
	_, err = s.db.Exec(`
		INSERT INTO gbbq_cache (code, synced_at, payload) VALUES (?, ?, ?)
		ON CONFLICT(code) DO UPDATE SET synced_at = excluded.synced_at, payload = excluded.payload
	`, code, syncedAt.Unix(), string(payload))
	return err
}

// parseTDXDateLocal reconstructs a TDX calendar date at 15:00 local time,
// matching injoyai/tdx protocol.GetTime (unit.go) and Gbbq.Time identically.
func parseTDXDateLocal(dateStr string) (time.Time, bool) {
	parts := strings.Split(dateStr, "-")
	if len(parts) != 3 {
		return time.Time{}, false
	}
	y, err1 := strconv.Atoi(parts[0])
	m, err2 := strconv.Atoi(parts[1])
	d, err3 := strconv.Atoi(parts[2])
	if err1 != nil || err2 != nil || err3 != nil {
		return time.Time{}, false
	}
	return time.Date(y, time.Month(m), d, 15, 0, 0, 0, time.Local), true
}

func stitchKlineLast(ks protocol.Klines) {
	for i := 1; i < len(ks); i++ {
		if ks[i] != nil && ks[i-1] != nil && ks[i].Last == 0 {
			ks[i].Last = ks[i-1].Close
		}
	}
}
