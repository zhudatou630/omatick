package server

import (
	"io/fs"
	"net/http"

	"omatick/internal/drawings"
	"omatick/internal/tdxsvc"
	"omatick/internal/theme"
	"omatick/internal/watchlist"
)

type Server struct {
	tdx       *tdxsvc.Service
	watchlist *watchlist.Store
	drawings  *drawings.Store
	theme     *theme.Watcher
	webFS     fs.FS
	mux       *http.ServeMux
}

func New(tdxSvc *tdxsvc.Service, wl *watchlist.Store, dr *drawings.Store, tw *theme.Watcher, webFS fs.FS) *Server {
	s := &Server{
		tdx:       tdxSvc,
		watchlist: wl,
		drawings:  dr,
		theme:     tw,
		webFS:     webFS,
		mux:       http.NewServeMux(),
	}
	s.registerRoutes()
	return s
}

func (s *Server) Handler() http.Handler {
	return s.mux
}

func (s *Server) registerRoutes() {
	s.mux.HandleFunc("GET /api/health", s.handleHealth)
	s.mux.HandleFunc("GET /api/theme", s.handleTheme)
	s.mux.HandleFunc("GET /api/theme/stream", s.handleThemeStream)
	s.mux.HandleFunc("GET /api/search", s.handleSearch)
	s.mux.HandleFunc("GET /api/watchlist", s.handleWatchlistGet)
	s.mux.HandleFunc("POST /api/watchlist", s.handleWatchlistAdd)
	s.mux.HandleFunc("DELETE /api/watchlist", s.handleWatchlistDelete)
	s.mux.HandleFunc("GET /api/drawings", s.handleDrawingsGet)
	s.mux.HandleFunc("PUT /api/drawings", s.handleDrawingsPut)
	s.mux.HandleFunc("GET /api/quote", s.handleQuote)
	s.mux.HandleFunc("GET /api/quotes", s.handleQuotes)
	s.mux.HandleFunc("GET /api/kline", s.handleKline)
	s.mux.HandleFunc("GET /api/minute", s.handleMinute)
	s.mux.HandleFunc("GET /api/trades", s.handleTrades)

	fileServer := http.FileServer(http.FS(s.webFS))
	s.mux.HandleFunc("GET /", func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/" {
			data, err := fs.ReadFile(s.webFS, "index.html")
			if err != nil {
				http.Error(w, "index.html not found", http.StatusInternalServerError)
				return
			}
			w.Header().Set("Content-Type", "text/html; charset=utf-8")
			w.Header().Set("Cache-Control", "no-cache")
			_, _ = w.Write(data)
			return
		}
		fileServer.ServeHTTP(w, r)
	})
}
