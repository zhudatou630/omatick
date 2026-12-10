package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"omatick/internal/config"
	"omatick/internal/drawings"
	"omatick/internal/server"
	"omatick/internal/tdxsvc"
	"omatick/internal/theme"
	"omatick/internal/watchlist"
	"omatick/web"
)

func main() {
	port := flag.Int("port", 17709, "local HTTP port (falls back to random free port if busy; 0 for random)")
	serveOnly := flag.Bool("serve", false, "run HTTP server only without launching browser window")
	flag.Parse()

	log.SetFlags(log.Ltime | log.Lshortfile)

	if err := config.EnsureDirs(); err != nil {
		log.Fatalf("create data dirs: %v", err)
	}

	wl, err := watchlist.NewStore(config.WatchlistPath())
	if err != nil {
		log.Fatalf("init watchlist: %v", err)
	}

	dr, err := drawings.NewStore(config.DrawingsPath())
	if err != nil {
		log.Fatalf("init drawings: %v", err)
	}

	tw := theme.NewWatcher(config.OmarchyThemeDir())
	defer tw.Close()

	tdxSvc, err := tdxsvc.NewService(config.DBDir())
	if err != nil {
		log.Fatalf("init tdx service: %v", err)
	}
	defer tdxSvc.Close()

	srv := server.New(tdxSvc, wl, dr, tw, web.FS)

	ln, addr, err := listenLocal(*port)
	if err != nil {
		log.Fatalf("listen local port: %v", err)
	}

	httpServer := &http.Server{
		Handler:           srv.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
	}

	url := fmt.Sprintf("http://%s", addr)
	log.Printf("omatick listening on %s", url)

	errCh := make(chan error, 1)
	go func() {
		if err := httpServer.Serve(ln); err != nil && err != http.ErrServerClosed {
			errCh <- err
		}
	}()

	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGINT, syscall.SIGTERM)

	var browserCmd *exec.Cmd
	browserDone := make(chan error, 1)

	if !*serveOnly {
		cmd, err := launchAppWindow(url)
		if err != nil {
			log.Printf("browser launch failed (%v); staying in server mode at %s", err, url)
		} else {
			browserCmd = cmd
			go func() {
				browserDone <- cmd.Wait()
			}()
		}
	}

	select {
	case sig := <-sigCh:
		log.Printf("received signal %s, shutting down...", sig)
	case err := <-errCh:
		log.Printf("http server error: %v", err)
	case err := <-browserDone:
		if err != nil {
			log.Printf("app window closed (%v), shutting down...", err)
		} else {
			log.Printf("app window closed, shutting down...")
		}
	}

	if browserCmd != nil && browserCmd.Process != nil {
		_ = browserCmd.Process.Signal(syscall.SIGTERM)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_ = httpServer.Shutdown(ctx)
}

func listenLocal(preferredPort int) (net.Listener, string, error) {
	if preferredPort > 0 {
		addr := fmt.Sprintf("127.0.0.1:%d", preferredPort)
		if ln, err := net.Listen("tcp", addr); err == nil {
			return ln, ln.Addr().String(), nil
		}
	}
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		return nil, "", err
	}
	return ln, ln.Addr().String(), nil
}

func findChromiumBrowser() (string, error) {
	candidates := []string{
		"google-chrome-stable",
		"chromium",
		"brave",
		"google-chrome",
		"microsoft-edge-stable",
		"vivaldi-stable",
	}
	for _, bin := range candidates {
		if p, err := exec.LookPath(bin); err == nil {
			return p, nil
		}
	}
	return "", fmt.Errorf("no Chromium-based browser found in PATH")
}

func launchAppWindow(url string) (*exec.Cmd, error) {
	browser, err := findChromiumBrowser()
	if err != nil {
		return nil, err
	}

	args := []string{
		"--app=" + url,
		"--class=" + config.AppName,
		"--user-data-dir=" + config.ChromeProfileDir(),
		"--window-size=1480,920",
		"--no-first-run",
		"--no-default-browser-check",
		"--no-proxy-server",
	}

	cmd := exec.Command(browser, args...)
	env := filteredEnv(os.Environ())
	fcPath := config.FontconfigPath()
	if _, err := os.Stat(fcPath); err == nil {
		env = append(env, "FONTCONFIG_FILE="+fcPath)
	}
	cmd.Env = env
	cmd.Stdout = nil
	cmd.Stderr = nil

	if err := cmd.Start(); err != nil {
		return nil, err
	}
	return cmd, nil
}

func filteredEnv(base []string) []string {
	out := make([]string, 0, len(base)+1)
	for _, kv := range base {
		k, _, _ := strings.Cut(kv, "=")
		switch strings.ToLower(k) {
		case "fontconfig_file", "http_proxy", "https_proxy", "all_proxy":
			continue
		default:
			out = append(out, kv)
		}
	}
	return out
}
