package main

import (
	"embed"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"strconv"
	"strings"
	"time"
)

//go:embed index.html
var interfaceFiles embed.FS

func main() {
	noBrowser := flag.Bool("no-browser", false, "do not open the browser automatically")
	flag.Parse()
	app := newSampler()
	mux := http.NewServeMux()
	mux.HandleFunc("GET /", func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/" {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-store")
		data, _ := interfaceFiles.ReadFile("index.html")
		w.Write(data)
	})
	mux.HandleFunc("GET /api/devices", func(w http.ResponseWriter, r *http.Request) {
		ids, err := devices()
		if err != nil {
			apiError(w, err, http.StatusInternalServerError)
			return
		}
		if ids == nil {
			ids = []string{}
		}
		writeJSON(w, map[string]any{"devices": ids})
	})
	mux.HandleFunc("GET /api/state", func(w http.ResponseWriter, r *http.Request) {
		session, _ := strconv.ParseUint(r.URL.Query().Get("session"), 10, 64)
		since, _ := strconv.ParseUint(r.URL.Query().Get("since"), 10, 64)
		writeJSON(w, app.read(session, since))
	})
	mux.HandleFunc("POST /api/connect", func(w http.ResponseWriter, r *http.Request) {
		if !sameOrigin(w, r) {
			return
		}
		var input struct {
			ID string `json:"id"`
		}
		if err := decodeInput(r, &input); err != nil {
			apiError(w, err, http.StatusBadRequest)
			return
		}
		if input.ID == "" {
			apiError(w, errors.New("请选择设备"), http.StatusBadRequest)
			return
		}
		if err := app.start(input.ID); err != nil {
			apiError(w, err, http.StatusConflict)
			return
		}
		writeJSON(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("POST /api/disconnect", func(w http.ResponseWriter, r *http.Request) {
		if !sameOrigin(w, r) {
			return
		}
		if r.Header.Get("Content-Type") != "application/json" {
			apiError(w, errors.New("JSON content type required"), http.StatusUnsupportedMediaType)
			return
		}
		app.disconnect()
		writeJSON(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("POST /api/query-pps", func(w http.ResponseWriter, r *http.Request) {
		if !sameOrigin(w, r) {
			return
		}
		if r.Header.Get("Content-Type") != "application/json" {
			apiError(w, errors.New("JSON content type required"), 415)
			return
		}
		if err := app.command(controlRequest{kind: "query"}); err != nil {
			apiError(w, err, 409)
			return
		}
		writeJSON(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("POST /api/set-pd", func(w http.ResponseWriter, r *http.Request) {
		if !sameOrigin(w, r) {
			return
		}
		var input struct {
			On             bool `json:"on"`
			OutputUnloaded bool `json:"outputUnloaded"`
		}
		if err := decodeInput(r, &input); err != nil {
			apiError(w, err, 400)
			return
		}
		if !input.OutputUnloaded {
			apiError(w, errors.New("必须确认 CC 输出端空载"), 400)
			return
		}
		if err := app.command(controlRequest{kind: "pd", on: input.On}); err != nil {
			apiError(w, err, 409)
			return
		}
		writeJSON(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("POST /api/set-pps", func(w http.ResponseWriter, r *http.Request) {
		if !sameOrigin(w, r) {
			return
		}
		var input struct {
			Voltage       int  `json:"voltage"`
			Current       int  `json:"current"`
			ConfirmedPage bool `json:"confirmedPage"`
		}
		if err := decodeInput(r, &input); err != nil {
			apiError(w, err, 400)
			return
		}
		if !input.ConfirmedPage || input.Voltage < 0 || input.Voltage > 65535 || input.Current < 0 || input.Current > 65535 {
			apiError(w, errors.New("确认 PPS 页面并输入有效 mV/mA"), 400)
			return
		}
		if err := app.command(controlRequest{kind: "pps", voltage: uint16(input.Voltage), current: uint16(input.Current)}); err != nil {
			apiError(w, err, 409)
			return
		}
		writeJSON(w, map[string]bool{"ok": true})
	})
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		log.Fatal(err)
	}
	url := "http://" + listener.Addr().String() + "/"
	fmt.Println("IoT Power CC Go:", url)
	server := &http.Server{Handler: mux, ReadHeaderTimeout: 5 * time.Second}
	if !*noBrowser {
		if err := exec.Command("rundll32.exe", "url.dll,FileProtocolHandler", url).Start(); err != nil {
			fmt.Fprintln(os.Stderr, "无法自动打开浏览器：", err)
		}
	}
	interrupt := make(chan os.Signal, 1)
	signal.Notify(interrupt, os.Interrupt)
	go func() { <-interrupt; app.disconnect(); server.Close() }()
	if err := server.Serve(listener); err != nil && !errors.Is(err, http.ErrServerClosed) {
		log.Fatal(err)
	}
}

func writeJSON(w http.ResponseWriter, value any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	json.NewEncoder(w).Encode(value)
}

func apiError(w http.ResponseWriter, err error, code int) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(code)
	json.NewEncoder(w).Encode(map[string]string{"error": err.Error()})
}

func decodeInput(r *http.Request, target any) error {
	if r.Header.Get("Content-Type") != "application/json" {
		return errors.New("JSON content type required")
	}
	return json.NewDecoder(http.MaxBytesReader(nil, r.Body, 1024)).Decode(target)
}

func sameOrigin(w http.ResponseWriter, r *http.Request) bool {
	origin := r.Header.Get("Origin")
	if origin != "" && origin != "http://"+r.Host {
		apiError(w, errors.New("origin not allowed"), http.StatusForbidden)
		return false
	}
	if !strings.HasPrefix(r.RemoteAddr, "127.0.0.1:") {
		apiError(w, errors.New("local requests only"), http.StatusForbidden)
		return false
	}
	return true
}
