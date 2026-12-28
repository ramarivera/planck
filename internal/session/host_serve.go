package session

import (
	"context"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"runtime"
	"strings"
	"sync"
	"time"

	"github.com/planckdotgg/planck/pkg/audio"
	"github.com/planckdotgg/planck/pkg/discovery"
	"github.com/planckdotgg/planck/pkg/encode"
	"github.com/planckdotgg/planck/pkg/input"
	"github.com/planckdotgg/planck/pkg/ratectl"
	"github.com/planckdotgg/planck/pkg/transport"
	"github.com/planckdotgg/planck/pkg/wire"
)

// Start listens and serves clients until Stop or ctx ends.
func (h *Host) Start(ctx context.Context) error {
	if h.cfg.OpenVideo == nil || h.cfg.Capabilities != nil {
		h.capabilities()
	}
	mediaHost, _, err := net.SplitHostPort(h.cfg.ListenAddr)
	if err != nil {
		return err
	}
	scfg := transport.ServerConfig{
		Certificate:  h.cert,
		Name:         h.Name(),
		Authorize:    h.authorize,
		PIN:          h.PIN,
		Negotiate:    h.negotiate,
		BeforeMedia:  h.preempt,
		MediaAddr:    net.JoinHostPort(mediaHost, fmt.Sprint(h.cfg.MediaPort)),
		FECMinLoss:   h.cfg.FECMinLoss,
		SimulateLoss: h.cfg.SimulateLoss,
		// The video loop answers RefInvalidate, with a keyframe when the
		// encoder cannot invalidate.
		RefInvalidation: true,
		// The video loop steers its frames by the client's display phase.
		DisplayPhase: true,
		InputTrace:   true,
		DeferControl: true,
		Handlers: transport.Handlers{
			Input: h.onInput, InputState: h.reconcileInput,
			Control: h.onControl,
		},
	}
	h.filesAllowed.Store(h.cfg.FileTransfer)
	if h.cfg.FileTransfer {
		_ = withDestination(h.cfg.FileTransferDir, func(dir string) error { sweepFiles(dir); return nil })
	}
	scfg.AllowFiles = h.filesAllowed.Load
	scfg.Handlers.FileControl = h.fileControl
	scfg.Handlers.FileStream = h.receiveFile
	if !h.cfg.NoMic {
		scfg.Handlers.Mic = h.onMic
	}
	h.startTrace()
	h.openInput()
	h.SetClipboard(h.cfg.Clipboard)
	scfg.Handlers.Clipboard = func(c *wire.Clip) {
		if sync := h.clip.Load(); sync != nil {
			sync.incoming(c)
		}
	}
	if h.cfg.OpenVideo == nil || h.cfg.Capabilities != nil {
		scfg.Capabilities, scfg.Resolve, scfg.Resize, scfg.SwitchDisplay = h.capabilitiesJSON, h.resolve, true, true
		// A calibration session streams the synthetic pattern through the
		// encoders the capabilities name.
		scfg.Calibration = true
	}
	srv, err := h.listen(h.cfg.ListenAddr, scfg)
	if err != nil {
		h.abortStart()
		return err
	}
	h.scfg = scfg
	h.srv.Store(srv)
	ctx, h.cancel = context.WithCancel(ctx)
	if h.cfg.DiscoveryAddr != "off" {
		if err := h.startDiscovery(ctx); err != nil {
			h.cancel()
			srv.Close()
			h.srv.Store(nil)
			h.abortStart()
			return err
		}
	}
	h.wg.Go(func() { h.acceptLoop(ctx) })
	h.wg.Go(func() { h.watchTrust(ctx) })
	h.setStarted(true)
	return nil
}

// openInput puts the injector in place before the listener opens, since
// the listener hands clients' input to onInput as soon as it serves.
func (h *Host) openInput() {
	if !h.cfg.InjectInput {
		return
	}
	inj := h.cfg.Injector
	if inj == nil {
		var err error
		if inj, err = h.openInjector(); err != nil {
			h.logf("planck: input injection unavailable: %v", err)
			return
		}
	}
	h.injMu.Lock()
	defer h.injMu.Unlock()
	h.inject, h.injClosed = inj, false
	if t, ok := inj.(input.SendTracer); ok {
		t.TraceSends(h.itrace.on, h.traceSent)
	}
	if pi, ok := inj.(PadInjector); ok {
		pi.SetGamepadType(h.GamepadSettings().Type)
	}
}

// abortStart closes what a Start that failed opened.
func (h *Host) abortStart() {
	h.closeInput()
	h.closeClipboard()
	h.stopTrace()
}

func (h *Host) startDiscovery(ctx context.Context) error {
	conn, err := discovery.OpenPort(h.cfg.DiscoveryAddr)
	if err != nil {
		return fmt.Errorf("session: discovery: %w", err)
	}
	h.disc = conn
	base := discovery.Beacon{
		HostID:          h.hostID,
		ControlPort:     uint16(h.Addr().(*net.UDPAddr).Port),
		CertFingerprint: h.Fingerprint(),
		OS:              runtime.GOOS,
	}
	beacon := func() discovery.Beacon {
		b := base
		b.Name = h.Name()
		return b
	}
	h.wg.Go(func() { _ = conn.Serve(ctx, beacon) })
	if ua, ok := conn.LocalAddr().(*net.UDPAddr); ok && !ua.IP.IsLoopback() {
		dst := beaconAddrs(uint16(ua.Port))
		h.wg.Go(func() { _ = discovery.AnnounceFunc(ctx, conn, beacon, dst, 2*time.Second) })
	}
	return nil
}

// beaconAddrs is where a host on discovery port port broadcasts beacons:
// that port, and the default one too when it is another, so that clients
// left on the default still list the host as online.
func beaconAddrs(port uint16) []netip.AddrPort {
	dst := discovery.BroadcastAddrs(port)
	if port != discovery.DefaultPort {
		dst = append(dst, discovery.BroadcastAddrs(discovery.DefaultPort)...)
	}
	return dst
}

// Only a successful reload can revoke a previously admitted session.
func (h *Host) activeTrusted(fp [32]byte) bool {
	_, ok, err := h.pairs.reloadPeer(fp)
	if err != nil {
		h.logf("planck: reload active session trust: %v", err)
		return true
	}
	return ok
}

// A separate settings process can revoke the active client.
func (h *Host) watchTrust(ctx context.Context) {
	tick := time.NewTicker(time.Second)
	defer tick.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-tick.C:
			st := h.current()
			if st == nil {
				continue
			}
			if h.activeTrusted(st.sess.PeerFingerprint()) {
				continue
			}
			h.mu.Lock()
			if h.cur != st {
				h.mu.Unlock()
				continue
			}
			h.cancelFilesLocked()
			h.clearStreamLocked(false)
			h.mu.Unlock()
			h.stopWithin(st)
		}
	}
}

func (h *Host) clearStreamLocked(reconnect bool) {
	h.cur = nil
	if clip := h.clip.Load(); clip != nil {
		clip.disconnected(reconnect)
	}
}

func (h *Host) acceptLoop(ctx context.Context) {
	for {
		sess, err := h.srv.Load().Accept(ctx)
		var he *transport.HandshakeError
		switch {
		case errors.As(err, &he):
			h.fail("client %v: %v", he.Remote, he.Err)
			continue
		case err != nil && ctx.Err() != nil:
			return
		case err != nil:
			if err := h.relisten(ctx, err); err != nil {
				if ctx.Err() != nil {
					return
				}
				h.halt(err)
				return
			}
			continue
		}
		if ctx.Err() != nil {
			sess.Close()
			return
		}
		st := newStream(h, sess)
		h.mu.Lock()
		if _, ok := h.pairs.lookup(sess.PeerFingerprint()); !ok {
			h.mu.Unlock()
			if st.mic != nil {
				st.mic.cancel()
			}
			// Revoked between its handshake and here.
			sess.Close()
			continue
		}
		h.sessions.Add(1)
		old := h.cur
		h.cancelFilesLocked()
		h.cur = st
		if clip := h.clip.Load(); clip != nil {
			clip.connected(sess)
		}
		h.mu.Unlock()
		if old != nil {
			h.takeover(old, sess.PeerName())
		}
		calibration := st.calibrate != ""
		if !calibration {
			h.claimInput(sess)
		}
		sess.EnableControl()
		h.logf("planck: %s connected from %v (%s)", sess.Identity(), sess.RemoteControlAddr(), st.path)
		if !calibration {
			h.sessionEvent(st, true)
		}
		h.wg.Go(func() {
			st.run(ctx)
			if !calibration {
				h.sessionEvent(st, false)
			}
			h.mu.Lock()
			if h.cur == st {
				h.cancelFilesLocked()
				h.clearStreamLocked(true)
			}
			replaced := h.cur != nil
			h.mu.Unlock()
			if !replaced && !calibration {
				h.askTrace(false)
			}
			h.endInput(st)
			if !replaced {
				h.releasePads()
			}
			if !calibration {
				h.streamEnded(st)
			}
		})
	}
}

// SessionEvent is a client's stream starting or ending: its codec and the
// kind of route, nothing of who the client is.
type SessionEvent struct {
	Started bool
	Codec   encode.Codec
	Path    ratectl.Path
}

func (h *Host) sessionEvent(st *stream, started bool) {
	if h.cfg.OnSession != nil {
		h.cfg.OnSession(SessionEvent{Started: started, Codec: st.params.Codec, Path: st.path})
	}
}

const (
	// relistenTries is how often a host opens its control port again after
	// the listener died, backing off from relistenBackoff, before it stops.
	relistenTries   = 5
	relistenBackoff = 100 * time.Millisecond
	// defaultStopWait is how long a new client, or Stop, waits for a
	// stream to tear down before it goes on without it.
	defaultStopWait = 5 * time.Second
)

// relisten opens the control port again after its listener died. The
// port stays the same, as discovery advertises it.
func (h *Host) relisten(ctx context.Context, cause error) error {
	old := h.srv.Load()
	addr := old.Addr().String()
	if host, _, err := net.SplitHostPort(h.cfg.ListenAddr); err == nil {
		addr = net.JoinHostPort(host, fmt.Sprint(old.Addr().(*net.UDPAddr).Port))
	}
	h.fail("control listener on %s stopped: %v; listening again", addr, cause)
	_ = old.Close()
	wait := relistenBackoff
	var err error
	for range relistenTries {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(wait):
		}
		var srv *transport.Server
		if srv, err = h.listen(addr, h.scfg); err == nil {
			srv.SetName(h.Name())
			h.mu.Lock()
			stopping := h.stopping
			if !stopping {
				h.srv.Store(srv)
			}
			h.mu.Unlock()
			if stopping {
				_ = srv.Close()
				return transport.ErrServerClosed
			}
			h.logf("planck: listening again on %v", srv.Addr())
			return nil
		}
		wait *= 2
	}
	return fmt.Errorf("session: control listener on %s: %w", addr, err)
}

// halt stops a host that can no longer take clients, discovery included,
// so it never advertises a port nothing answers on.
func (h *Host) halt(err error) {
	h.haltErr.Store(&err)
	h.fail("%v; stopping the host", err)
	go h.Stop()
}

// Done closes once the host stopped, by Stop or on its own; Err then says
// why it stopped on its own.
func (h *Host) Done() <-chan struct{} { return h.done }

// Err is why the host stopped on its own, or nil.
func (h *Host) Err() error {
	if e := h.haltErr.Load(); e != nil {
		return *e
	}
	return nil
}

// stopStream ends st, which the caller took out of h.cur: it drops the
// rest of its client's input and lets go of what that client held before
// the teardown, which an input callback still running can hold up.
func (h *Host) stopStream(st *stream) {
	h.retireStream(st)
	st.end()
	<-st.done
}

// stopWithin is stopStream waiting up to stopWait, so a teardown that
// hangs cannot hold up the client taking over.
func (h *Host) stopWithin(st *stream) {
	if !h.within(func() { h.stopStream(st) }) {
		h.fail("the stream of %s took over %v to stop; going on without it", st.sess.Identity(), h.stopWait)
	}
}

// within runs fs at once and waits up to stopWait for them all,
// reporting whether they returned; they keep running after that.
func (h *Host) within(fs ...func()) bool {
	var wg sync.WaitGroup
	for _, f := range fs {
		wg.Go(f)
	}
	finished := make(chan struct{})
	go func() {
		wg.Wait()
		close(finished)
	}()
	select {
	case <-finished:
		return true
	case <-time.After(h.stopWait):
		return false
	}
}

func (h *Host) fail(format string, args ...any) {
	msg := fmt.Sprintf(format, args...)
	h.mu.Lock()
	h.lastErr = msg
	h.mu.Unlock()
	h.logf("planck: %s", msg)
}

type pinFailures struct {
	count int
	until time.Time
}

func (h *Host) rotatePINLocked() {
	if h.cfg.PIN != "" {
		return
	}
	for {
		pin, err := newPIN()
		if err != nil {
			h.pin = ""
			return
		}
		if pin != h.pin {
			h.pin = pin
			return
		}
	}
}

func (h *Host) checkPIN(info transport.AuthInfo) error {
	h.pinMu.Lock()
	defer h.pinMu.Unlock()
	now := h.pinNow()
	ip := info.RemoteAddr.Addr().Unmap()
	local := h.pinAttempts[ip]
	if now.Before(h.globalPIN.until) || now.Before(local.until) {
		return errors.New("wrong PIN")
	}
	if info.PINVerified {
		delete(h.pinAttempts, ip)
		for addr, failure := range h.pinAttempts {
			if now.Sub(failure.until) > time.Minute {
				delete(h.pinAttempts, addr)
			}
		}
		h.globalPIN = pinFailures{}
		return nil
	}
	local.count++
	local.until = now
	h.globalPIN.count++
	if local.count >= 3 {
		local.until = now.Add(time.Second << (local.count - 3))
	}
	h.pinAttempts[ip] = local
	if local.count >= 5 || h.globalPIN.count >= 5 {
		h.rotatePINLocked()
		h.globalPIN = pinFailures{until: now.Add(time.Minute)}
		clear(h.pinAttempts)
	}
	return errors.New("wrong PIN")
}

func (h *Host) authorize(ctx context.Context, info transport.AuthInfo) (string, error) {
	if info.Method == wire.AuthPIN {
		if err := h.checkPIN(info); err != nil {
			return "", err
		}
	}
	return h.trust(ctx, info)
}

func (h *Host) preempt(fp [32]byte, name string) error {
	if _, ok := h.pairs.lookup(fp); !ok {
		return ErrNotPaired
	}
	h.mu.Lock()
	st := h.cur
	h.cancelFilesLocked()
	h.clearStreamLocked(true)
	h.mu.Unlock()
	if st == nil {
		// What is held is from a client that already left, whose stream
		// may not have let go yet; the one authorizing has sent nothing.
		h.retireInput(nil)
		return nil
	}
	h.takeover(st, name)
	return nil
}

func (h *Host) takeover(st *stream, name string) {
	name = strings.Join(strings.Fields(name), " ")
	if name == "" {
		name = "another client"
	}
	msg := fmt.Sprintf("taken over by %.80s", name)
	_ = st.sess.SendControl(&wire.Goodbye{Reason: wire.GoodbyeNormal, Message: msg})
	h.stopWithin(st)
}

func (h *Host) trust(ctx context.Context, info transport.AuthInfo) (string, error) {
	name := info.DeviceName
	now := time.Now()
	c, ok, err := h.pairs.seen(info.ClientFingerprint, now)
	if ok {
		if err != nil {
			h.logf("planck: note when %s was last seen: %v", c.Name, err)
		}
		return "paired:" + c.Name, nil
	}
	if err != nil {
		return "", err
	}
	if info.Method == wire.AuthPIN && info.PINVerified {
		if err := h.pairs.add(info.ClientFingerprint, PairedClient{Name: name, Method: "pin", PairedAt: now, LastSeen: now}); err != nil {
			return "", err
		}
		h.pinMu.Lock()
		h.rotatePINLocked()
		h.pinMu.Unlock()
		return "pin:" + name, nil
	}
	if info.Method == wire.AuthTailscale && h.whois != nil && !h.cfg.NoTailscale && !(h.requireLANPIN && isLANAddr(info.RemoteAddr.Addr())) {
		id, err := h.whois.WhoIs(ctx, info.RemoteAddr.String())
		if err == nil && id.IsSameUser {
			if err := h.pairs.add(info.ClientFingerprint, PairedClient{Name: name, Method: "tailscale:" + id.LoginName, PairedAt: now, LastSeen: now}); err != nil {
				return "", err
			}
			return "tailscale:" + id.LoginName, nil
		}
	}
	if info.Method == wire.AuthPIN {
		return "", errors.New("wrong PIN")
	}
	return "", errors.New("this device is not paired: enter the host's PIN")
}

// tailnetULA is Tailscale's IPv6 range, inside the private fc00::/7.
var tailnetULA = netip.MustParsePrefix("fd7a:115c:a1e0::/48")

// isLANAddr reports whether a is a private or link-local address off the
// tailnet: a peer on the local network.
func isLANAddr(a netip.Addr) bool {
	a = a.Unmap()
	return (a.IsPrivate() || a.IsLinkLocalUnicast()) && !tailnetULA.Contains(a)
}

func (h *Host) negotiate(req wire.SessionConfig) (wire.SessionConfig, error) {
	c := h.cfg
	acc := req
	if req.Codec > wire.CodecPyroWave || req.Chroma > wire.Chroma444 {
		return acc, errors.New("invalid codec or chroma")
	}
	switch {
	case c.Codec != 0:
		acc.Codec = codecToWire(c.Codec)
	case acc.Codec == 0:
		acc.Codec = wire.CodecHEVC
	}
	switch {
	case c.Chroma != 0:
		acc.Chroma = chromaToWire(c.Chroma)
	case acc.Chroma == 0:
		acc.Chroma = wire.Chroma420
	}
	if c.Width > 0 && c.Height > 0 && (c.Synth || req.Width == 0) {
		acc.Width, acc.Height = uint16(c.Width), uint16(c.Height)
	}
	if c.FPS > 0 && (req.FPS == 0 || int(req.FPS) > c.FPS) {
		acc.FPS = uint16(c.FPS)
	}
	if c.BitrateKbps > 0 && (req.BitrateKbps == 0 || int(req.BitrateKbps) > c.BitrateKbps) {
		acc.BitrateKbps = uint32(c.BitrateKbps)
	}
	if acc.BitrateKbps == 0 {
		acc.BitrateKbps = 20_000
	}
	if c.Slices > 0 {
		acc.Slices = uint8(c.Slices)
	}
	acc.Slices = max(1, min(acc.Slices, wire.MaxSlices))
	acc.SubFrame = c.SubFrame && acc.Slices > 1
	if c.NoAudio || req.AudioChannels == 0 {
		acc.AudioSampleRate, acc.AudioChannels = 0, 0
	} else {
		acc.AudioSampleRate, acc.AudioChannels = audio.SampleRate, audio.Channels
	}
	return acc, nil
}

// chroma is the coded chroma for an accepted config: the host's own choice
// when set, else the wire's subsampling at 8 bits.
func (h *Host) chroma(acc wire.SessionConfig) encode.Chroma {
	if h.cfg.Chroma != 0 {
		return h.cfg.Chroma
	}
	if acc.Chroma == wire.Chroma444 {
		return encode.YUV444
	}
	return encode.NV12
}
