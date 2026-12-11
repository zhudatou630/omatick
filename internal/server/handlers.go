package server

import (
	"encoding/json"
	"fmt"
	"net/http"
	"strconv"
	"strings"
	"time"

	"omatick/internal/tdxsvc"
)

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(v)
}

func writeErr(w http.ResponseWriter, status int, msg string) {
	writeJSON(w, status, map[string]string{"error": msg})
}

func (s *Server) handleHealth(w http.ResponseWriter, r *http.Request) {
	ready, count, initErr := s.tdx.Ready()
	writeJSON(w, http.StatusOK, map[string]any{
		"ok":      ready,
		"symbols": count,
		"trading": tdxsvc.IsTradingSession(time.Now()),
		"error":   initErr,
		"time":    time.Now().Format(time.RFC3339),
	})
}

func (s *Server) handleTheme(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, s.theme.Current())
}

func (s *Server) handleThemeStream(w http.ResponseWriter, r *http.Request) {
	flusher, ok := w.(http.Flusher)
	if !ok {
		http.Error(w, "streaming unsupported", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Connection", "keep-alive")

	send := func(v any) bool {
		b, err := json.Marshal(v)
		if err != nil {
			return false
		}
		if _, err := fmt.Fprintf(w, "event: theme\ndata: %s\n\n", b); err != nil {
			return false
		}
		flusher.Flush()
		return true
	}

	if !send(s.theme.Current()) {
		return
	}

	ch, unsub := s.theme.Subscribe()
	defer unsub()

	keepalive := time.NewTicker(25 * time.Second)
	defer keepalive.Stop()

	for {
		select {
		case <-r.Context().Done():
			return
		case colors := <-ch:
			if !send(colors) {
				return
			}
		case <-keepalive.C:
			if _, err := fmt.Fprint(w, ": ping\n\n"); err != nil {
				return
			}
			flusher.Flush()
		}
	}
}

func (s *Server) handleSearch(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query().Get("q")
	limit, _ := strconv.Atoi(r.URL.Query().Get("limit"))
	results := s.tdx.Search(q, limit)
	writeJSON(w, http.StatusOK, map[string]any{
		"query":   q,
		"count":   len(results),
		"results": results,
	})
}

type WatchlistRow struct {
	Code      string  `json:"code"`
	Number    string  `json:"number"`
	Name      string  `json:"name"`
	Kind      string  `json:"kind"`
	Decimal   int8    `json:"decimal"`
	Price     float64 `json:"price"`
	PrevClose float64 `json:"prevClose"`
	Change    float64 `json:"change"`
	ChangePct float64 `json:"changePct"`
	Auction   bool    `json:"auction,omitempty"`
}

func (s *Server) handleWatchlistGet(w http.ResponseWriter, r *http.Request) {
	items := s.watchlist.List()
	codes := make([]string, len(items))
	for i, it := range items {
		codes[i] = it.Code
	}

	quoteMap := make(map[string]*tdxsvc.QuoteData, len(codes))
	if r.URL.Query().Get("quotes") != "0" && len(codes) > 0 {
		if qs, err := s.tdx.GetQuotes(codes); err == nil {
			for _, q := range qs {
				quoteMap[strings.ToLower(q.Code)] = q
			}
		}
	}

	rows := make([]WatchlistRow, 0, len(items))
	for _, it := range items {
		lc := strings.ToLower(it.Code)
		entry, _ := s.tdx.Lookup(lc)
		name := entry.Name
		if name == "" {
			name = it.Name
		}
		if name == "" {
			name = strings.ToUpper(lc)
		}
		dec := entry.Decimal
		if dec < 2 {
			dec = 2
		}
		row := WatchlistRow{
			Code:    lc,
			Number:  entry.Number,
			Name:    name,
			Kind:    entry.Kind,
			Decimal: dec,
		}
		if q, ok := quoteMap[lc]; ok {
			row.Price = q.Price
			row.PrevClose = q.PrevClose
			row.Change = q.Change
			row.ChangePct = q.ChangePct
			row.Auction = q.Auction
			if q.Name != "" {
				row.Name = q.Name
			}
		}
		rows = append(rows, row)
	}

	writeJSON(w, http.StatusOK, map[string]any{
		"items":   rows,
		"trading": tdxsvc.IsTradingSession(time.Now()),
	})
}

func (s *Server) handleWatchlistAdd(w http.ResponseWriter, r *http.Request) {
	var body struct {
		Code string `json:"code"`
		Name string `json:"name"`
	}
	if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
		writeErr(w, http.StatusBadRequest, "invalid json body")
		return
	}
	norm, err := s.tdx.NormalizeCode(body.Code)
	if err != nil {
		writeErr(w, http.StatusBadRequest, err.Error())
		return
	}
	entry, _ := s.tdx.Lookup(norm)
	name := entry.Name
	if name == "" {
		name = body.Name
	}
	items, err := s.watchlist.Add(norm, name)
	if err != nil {
		writeErr(w, http.StatusInternalServerError, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"items": items, "added": norm})
}

func (s *Server) handleWatchlistDelete(w http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("code")
	if strings.TrimSpace(code) == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	if norm, err := s.tdx.NormalizeCode(code); err == nil {
		code = norm
	}
	items, err := s.watchlist.Remove(code)
	if err != nil {
		writeErr(w, http.StatusInternalServerError, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"items": items, "removed": code})
}

func (s *Server) handleQuote(w http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("code")
	if strings.TrimSpace(code) == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	q, err := s.tdx.GetQuote(code)
	if err != nil {
		writeErr(w, http.StatusBadGateway, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, q)
}

func (s *Server) handleQuotes(w http.ResponseWriter, r *http.Request) {
	raw := r.URL.Query().Get("codes")
	if strings.TrimSpace(raw) == "" {
		writeJSON(w, http.StatusOK, map[string]any{"quotes": []*tdxsvc.QuoteData{}})
		return
	}
	parts := strings.Split(raw, ",")
	qs, err := s.tdx.GetQuotes(parts)
	if err != nil {
		writeErr(w, http.StatusBadGateway, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"quotes":  qs,
		"trading": tdxsvc.IsTradingSession(time.Now()),
	})
}

func (s *Server) handleKline(w http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("code")
	if strings.TrimSpace(code) == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	period := r.URL.Query().Get("period")
	adjust := r.URL.Query().Get("adjust")
	limit, _ := strconv.Atoi(r.URL.Query().Get("limit"))
	tail, _ := strconv.Atoi(r.URL.Query().Get("tail"))
	before, _ := strconv.ParseInt(r.URL.Query().Get("before"), 10, 64)
	offset, _ := strconv.Atoi(r.URL.Query().Get("offset"))
	refresh := r.URL.Query().Get("refresh") == "1"

	resp, err := s.tdx.GetKline(code, period, adjust, tdxsvc.KlineOptions{
		Limit:        limit,
		Tail:         tail,
		Before:       before,
		Offset:       offset,
		ForceRefresh: refresh,
	})
	if err != nil {
		writeErr(w, http.StatusBadGateway, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleMinute(w http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("code")
	if strings.TrimSpace(code) == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	resp, err := s.tdx.GetMinute(code)
	if err != nil {
		writeErr(w, http.StatusBadGateway, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleTrades(w http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("code")
	if strings.TrimSpace(code) == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	count, _ := strconv.Atoi(r.URL.Query().Get("count"))
	resp, err := s.tdx.GetTrades(code, count)
	if err != nil {
		writeErr(w, http.StatusBadGateway, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleDrawingsGet(w http.ResponseWriter, r *http.Request) {
	code := strings.TrimSpace(r.URL.Query().Get("code"))
	if code == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	if norm, err := s.tdx.NormalizeCode(code); err == nil {
		code = norm
	}
	items := s.drawings.Get(code)
	writeJSON(w, http.StatusOK, map[string]any{
		"code":  code,
		"items": items,
	})
}

func (s *Server) handleDrawingsPut(w http.ResponseWriter, r *http.Request) {
	code := strings.TrimSpace(r.URL.Query().Get("code"))
	if code == "" {
		writeErr(w, http.StatusBadRequest, "missing code")
		return
	}
	if norm, err := s.tdx.NormalizeCode(code); err == nil {
		code = norm
	}
	r.Body = http.MaxBytesReader(w, r.Body, 2<<20) // 2 MiB guard
	var body struct {
		Items []json.RawMessage `json:"items"`
	}
	if err := json.NewDecoder(r.Body).Decode(&body); err != nil {
		writeErr(w, http.StatusBadRequest, "invalid json body")
		return
	}
	if err := s.drawings.Set(code, body.Items); err != nil {
		writeErr(w, http.StatusInternalServerError, err.Error())
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"code":  code,
		"count": len(body.Items),
	})
}
