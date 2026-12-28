package session

import (
	"context"
	"crypto/tls"
	"encoding/hex"
	"errors"
	"fmt"
	"log"
	"net"
	"net/netip"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/planckdotgg/planck/pkg/audio"
	"github.com/planckdotgg/planck/pkg/capture/cursor"
	"github.com/planckdotgg/planck/pkg/clipboard"
	"github.com/planckdotgg/planck/pkg/config"
	"github.com/planckdotgg/planck/pkg/defaults"
	"github.com/planckdotgg/planck/pkg/discovery"
	"github.com/planckdotgg/planck/pkg/encode"
	"github.com/planckdotgg/planck/pkg/input"
	"github.com/planckdotgg/planck/pkg/inputtrace"
	"github.com/planckdotgg/planck/pkg/tailscale"
	"github.com/planckdotgg/planck/pkg/transport"
	"github.com/planckdotgg/planck/pkg/wire"
)

// WhoIser resolves a tailnet peer; *tailscale.Client is one.
type WhoIser interface {
	WhoIs(ctx context.Context, remoteAddr string) (*tailscale.PeerIdentity, error)
}

// HostConfig configures a Host. The zero value of each field is usable;
// DefaultHostConfig has the production ports.
type HostConfig struct {
	FileTransfer    bool
	FileTransferDir string
	// ConfigDir holds host.json, the host identity and the paired clients.
	// Empty uses config.Dir().
	ConfigDir string
	// Name overrides host.json's name for this run; SetName renames for
	// good.
	Name string
	// ListenAddr is the QUIC control address; empty means ":41001".
	ListenAddr string
	// MediaPort is the UDP media port; 0 picks a free one per session.
	MediaPort int
	// DiscoveryAddr answers LAN probes and sends beacons; empty means
	// ":41000", "off" disables discovery.
	DiscoveryAddr string

	Display string
	// Adapter picks the encoding GPU by a substring of its name or its
	// vendor ("NVIDIA", "AMD", "Intel"); empty encodes on the GPU that owns
	// the frames.
	Adapter string
	// Codec and Chroma zero take the client's request, then HEVC 4:2:0.
	Codec       encode.Codec
	Chroma      encode.Chroma
	Width       int
	Height      int
	FPS         int
	BitrateKbps int
	Slices      int
	SubFrame    bool
	// Split is split-frame encode; SplitAuto applies encode.Config's rule
	// on LAN paths and stays off elsewhere, where the extra bits cost more
	// than the time saved.
	Split encode.Split
	// Synth streams a generated pattern at Width x Height and FPS on the
	// Adapter GPU instead of a display, for benchmarks without a monitor.
	Synth bool
	// Policy is the host owner's overrides for clients that send their
	// capabilities; it beats theirs. It is merged over host.json's policy.
	// Codec through Split above apply to older clients only.
	Policy defaults.UserOverrides
	// VDDPrimary makes a session's virtual display the primary one, so
	// games open on it; off, it extends the desktop.
	VDDPrimary bool

	// PIN is a fixed pairing PIN; empty generates one that changes after
	// each pairing.
	PIN     string
	NoAudio bool
	// InjectInput replays client input as real OS events. Off by default:
	// tests must never move the cursor of the machine they run on.
	InjectInput bool
	// NoTailscale turns off trusting devices of the same tailnet user.
	NoTailscale bool
	// InputTrace traces input and the cursor (pkg/inputtrace) from Start
	// to Stop, in the config directory's logs; without it the host traces
	// while a client asks it to.
	InputTrace bool

	// OpenVideo replaces DefaultVideoOpener.
	OpenVideo VideoOpener
	// OpenVirtualDisplay replaces SudoVDA: it makes a session's virtual
	// display for p, with a stable ID from seed.
	OpenVirtualDisplay func(p VideoParams, seed []byte, primary bool) (VirtualDisplay, error)
	// Capabilities replaces the probe of this machine's encoders, displays
	// and virtual display driver. Without it, a host with its own
	// OpenVideo does not offer wire.FeatureCapabilities: it cannot know
	// what that pipeline does, so clients get the legacy negotiation.
	Capabilities func() defaults.HostCapabilities
	// OpenAudio replaces the platform loopback capturer.
	OpenAudio func() (audio.Capturer, error)
	// AudioExcludePIDs are processes, such as a voice chat app, whose
	// audio the stream leaves out besides Planck's own (macOS only).
	AudioExcludePIDs []int
	// AudioExcludeApps are apps by name whose processes each session
	// leaves out of the sound, as AudioExcludePIDs (macOS only).
	AudioExcludeApps []string
	// AudioDevice records one output device by audio.Device ID, Planck
	// included (Windows); empty records everything but Planck.
	AudioDevice string
	// Session is what hosting does around a session; SetSessionSettings
	// changes it live. System replaces the OS actions it takes.
	Session SessionSettings
	System  SystemHooks
	// NoMic refuses the client's microphone.
	NoMic bool
	// MicDevice picks the virtual input device the client's microphone
	// plays into by a substring of its name; empty finds a known one.
	MicDevice string
	// FindVirtualMic and OpenMicSink replace audio.FindVirtualMic and
	// audio.OpenMicSink.
	FindVirtualMic func(want string) (audio.VirtualMic, error)
	OpenMicSink    func(audio.VirtualMic) (audio.MicSink, error)
	// Clipboard is what the host shares: Send is host to client, Receive
	// client to host.
	Clipboard ClipboardConfig
	// ClipboardExplicit makes this run override a saved direction, including off.
	ClipboardExplicit bool
	// OpenClipboard replaces clipboard.Open.
	OpenClipboard func() (clipboard.Board, error)
	// Injector replaces the platform injector when InjectInput is set.
	Injector input.Injector
	// OnInput sees every valid input event, injected or not.
	OnInput func(input.Event)
	// OnSession hears each client's stream start and end, from the
	// stream's goroutine.
	OnSession func(SessionEvent)
	// ReadCursor replaces cursor.Read, the host's system cursor that
	// clients reading wire.CursorState hear of.
	ReadCursor func() (cursor.State, error)
	// ReadCursorShape replaces cursor.ReadShape, the image of the cursor
	// clients reading wire.CursorShape see.
	ReadCursorShape func(cursor.State) (cursor.Shape, error)
	// InputArea replaces the system's layout of the display with this ID,
	// which a stream follows when the display changes mode under it.
	InputArea func(id string) (display, desktop input.Rect, err error)
	// WhoIs replaces the local Tailscale daemon client.
	WhoIs WhoIser
	// FECMinLoss keeps parity for at least this loss rate.
	FECMinLoss float64
	// SimulateLoss drops this fraction of outgoing media datagrams.
	SimulateLoss float64
	Logf         func(format string, args ...any)
}

// DefaultHostConfig is the configuration of cmd/planck-host before flags.
func DefaultHostConfig() HostConfig {
	return HostConfig{
		FileTransfer:  true,
		ListenAddr:    fmt.Sprintf(":%d", config.DefaultControlPort),
		MediaPort:     config.DefaultMediaPort,
		DiscoveryAddr: fmt.Sprintf(":%d", discovery.DefaultPort),
		FPS:           60,
		BitrateKbps:   50_000,
		Width:         1920,
		Height:        1080,
		Slices:        1,
	}
}

// FromStored is c with the hosting settings host.json keeps: the ports
// and discovery, the capture display, the encoding GPU, the virtual
// display's primary flag, a fixed PIN, what clients may do, the sound and
// the virtual mic, and the session settings. NewHost reads the name, the
// policy and the trust settings itself.
func (c HostConfig) FromStored(s config.HostConfig) HostConfig {
	listenHost, _, err := net.SplitHostPort(c.ListenAddr)
	if err != nil {
		listenHost = ""
	}
	c.ListenAddr = net.JoinHostPort(listenHost, fmt.Sprint(s.ControlPort))
	c.MediaPort = int(s.MediaPort)
	c.DiscoveryAddr = "off"
	if s.DiscoveryPort != 0 {
		c.DiscoveryAddr = fmt.Sprintf(":%d", s.DiscoveryPort)
	}
	c.Display, c.VDDPrimary, c.PIN = s.Display, s.VDDPrimary, s.FixedPIN
	if s.Adapter != "" {
		c.Adapter = s.Adapter
	}
	c.InjectInput = c.InjectInput && !s.NoInput
	c.AudioExcludeApps, c.AudioDevice = s.AudioExcludeApps.Names(), s.AudioDevice
	switch s.VirtualMic {
	case "":
	case config.VirtualMicOff:
		c.NoMic = true
	default:
		c.MicDevice = s.VirtualMic
	}
	c.Session = SessionSettings{StayAwake: s.StayAwake, LockOnDisconnect: s.LockOnDisconnect, MuteSpeakers: s.MuteSpeakers,
		PrivacyMode: s.PrivacyMode, IdleTimeout: time.Duration(s.IdleTimeoutMinutes) * time.Minute}
	c.FileTransfer, c.FileTransferDir = s.FileTransfer, s.FileTransferDir
	c.Clipboard = storedClipboard(s.Clipboard)
	c.ClipboardExplicit = true
	return c
}

func storedClipboard(direction string) ClipboardConfig {
	switch direction {
	case config.ClipboardBoth:
		return ClipboardConfig{Send: true, Receive: true}
	case config.ClipboardHostToClient:
		return ClipboardConfig{Send: true}
	case config.ClipboardClientToHost:
		return ClipboardConfig{Receive: true}
	}
	return ClipboardConfig{}
}

// HostStats is a snapshot of the host and its current client.
type HostStats struct {
	Connected  bool
	Client     string
	ClientAddr string
	Path       string
	Video      VideoInfo
	FPS        float64
	SentKbps   float64
	TargetKbps int
	EncodeMs   Latency
	RTTMs      float64
	// FECLossPct is the smoothed pre-FEC loss the parity is sized for, and
	// FECParityPct the parity it added to the last frame.
	FECLossPct   float64
	FECParityPct float64
	Frames       uint64
	Keyframes    uint64
	Dropped      uint64
	PLIs         uint64
	AudioPackets uint64
	Mic          MicStats
	Clipboard    ClipboardStats
	InputEvents  uint64
	InputErrors  uint64
	// Report is the client's last StatsReport.
	Report wire.StatsReport
	// Profile is what the session resolved to, nil for an older client;
	// VirtualDisplay is the GDI name of its virtual display, if any.
	Profile        *defaults.ResolvedProfile
	VirtualDisplay string
	Sessions       uint64
	LastError      string
}

// Host serves one client at a time; a new client takes over.
type Host struct {
	cfg    HostConfig
	dir    string
	name   atomic.Pointer[string]
	hostID string
	cert   tls.Certificate
	fp     [32]byte
	pairs  *pairings
	whois  WhoIser
	open   VideoOpener
	inject input.Injector
	// held is what inject holds down, let go of as each client leaves.
	held input.Held
	// inputOwner is the session whose input is injected and held, nil
	// until the next session sends or is admitted. retired are sessions
	// taken over or ended whose callbacks may still be running; their
	// input is dropped.
	inputOwner *transport.Session
	inputOrder inputOrder
	keyWatch   *time.Timer
	retired    map[*transport.Session]struct{}
	// injMu orders every use of inject against Stop closing it; injClosed
	// is set once Stop let go of held and closed inject.
	injMu     sync.Mutex
	injClosed bool
	// openInjector and closeVDD replace newInjector and vdd.close.
	openInjector func() (input.Injector, error)
	closeVDD     func() error
	logf         func(string, ...any)

	pinMu       sync.Mutex
	pin         string
	pinNow      func() time.Time
	pinAttempts map[netip.Addr]pinFailures
	globalPIN   pinFailures
	// requireLANPIN pairs an unpaired client on a LAN address only by the
	// PIN, never by its Tailscale identity.
	requireLANPIN bool

	srv  atomic.Pointer[transport.Server]
	scfg transport.ServerConfig
	// listen opens the control listener: transport.Listen unless a test
	// sets another.
	listen   func(addr string, cfg transport.ServerConfig) (*transport.Server, error)
	disc     *discovery.Port
	cancel   context.CancelFunc
	wg       sync.WaitGroup
	stopOnce sync.Once
	// done closes once the host stopped; haltErr says why, when it stopped
	// on its own.
	done    chan struct{}
	haltErr atomic.Pointer[error]
	// stopWait bounds each wait for a stream's teardown.
	stopWait time.Duration

	mu sync.Mutex
	// stopping is set once Stop runs, so a listener opened again after
	// that is closed rather than published.
	stopping     bool
	cur          *stream
	incoming     *incomingFiles
	filesAllowed atomic.Bool
	report       wire.StatsReport
	lastErr      string
	sessions     atomic.Uint64
	inputs       atomic.Uint64
	inputErr     atomic.Uint64
	// absMoves counts the absolute moves injected, and absTarget holds
	// the last one's, X in the high half, for warpCapture.
	absMoves  atomic.Uint32
	absTarget atomic.Uint32

	inputTrace *tracer[inputTraceRow]
	itrace     hostTrace

	caps hostCapsCache
	vdd  vddManager
	clip atomic.Pointer[clipSync]

	sys  hostSys
	pads hostPads
	// lastInput is when the client last sent input, on clock.
	lastInput atomic.Int64
	clock     func() int64
}

// NewHost loads or creates the host's identity and paired clients.
func NewHost(cfg HostConfig) (*Host, error) {
	dir := cfg.ConfigDir
	if dir == "" {
		d, err := config.Dir()
		if err != nil {
			return nil, err
		}
		dir = d
	}
	stored, err := config.LoadHostConfig(dir)
	if err != nil {
		return nil, err
	}
	if err := config.SaveHostConfig(dir, stored); err != nil {
		return nil, err
	}
	if !cfg.ClipboardExplicit && stored.Clipboard != "" {
		cfg.Clipboard = storedClipboard(stored.Clipboard)
	}
	cfg.FileTransfer = cfg.FileTransfer && stored.FileTransfer
	if cfg.FileTransferDir == "" {
		cfg.FileTransferDir = stored.FileTransferDir
	}
	cfg.Policy = defaults.Merge(stored.Policy, cfg.Policy)
	if !stored.AllowTailscaleSameUser {
		cfg.NoTailscale = true
	}
	if err := cfg.Policy.Validate(); err != nil {
		return nil, fmt.Errorf("session: host policy: %w", err)
	}
	cert, err := config.LoadOrCreateIdentity(stored.CertPath, stored.KeyPath, "planck-host "+stored.HostID)
	if err != nil {
		return nil, err
	}
	pairs, err := loadPairings(filepath.Join(dir, PairedClientsFile))
	if err != nil {
		return nil, err
	}
	pads, err := config.LoadGamepadConfig(dir)
	if err != nil {
		return nil, err
	}
	if cfg.ListenAddr == "" {
		cfg.ListenAddr = fmt.Sprintf(":%d", config.DefaultControlPort)
	}
	if cfg.DiscoveryAddr == "" {
		cfg.DiscoveryAddr = fmt.Sprintf(":%d", discovery.DefaultPort)
	}
	if cfg.FPS <= 0 && cfg.Synth {
		cfg.FPS = 60
	}
	h := &Host{inputTrace: newTracer[inputTraceRow](traceInputEnv), itrace: hostTrace{t: inputtrace.Host}, cfg: cfg, dir: dir, hostID: stored.HostID, cert: cert, fp: transport.CertFingerprint(cert), pairs: pairs,
		whois: cfg.WhoIs, open: cfg.OpenVideo, logf: cfg.Logf, requireLANPIN: stored.RequirePINForLAN,
		pin: cfg.PIN, pinNow: time.Now, pinAttempts: make(map[netip.Addr]pinFailures),
		listen: transport.Listen, done: make(chan struct{}), stopWait: defaultStopWait}
	if h.logf == nil {
		h.logf = log.Printf
	}
	h.openInjector, h.closeVDD = newInjector, h.vdd.close
	h.sys.set, h.sys.hooks = cfg.Session, cfg.System.withDefaults()
	h.pads.set = GamepadHostSettingsOf(pads)
	name := cfg.Name
	if name == "" {
		name = stored.Name
	}
	h.setLiveName(name)
	if h.open == nil {
		h.open = DefaultVideoOpener
	}
	if h.whois == nil && !cfg.NoTailscale {
		h.whois = tailscale.New()
	}
	if h.pin == "" {
		if h.pin, err = newPIN(); err != nil {
			return nil, err
		}
	}
	return h, nil
}

func (h *Host) HostID() string { return h.hostID }

// Name is the name clients see.
func (h *Host) Name() string { return *h.name.Load() }

// MaxHostNameLen is the longest name SetName takes, in bytes.
const MaxHostNameLen = 64

// SetName renames the host in host.json and, at once, in its discovery
// replies, its next beacon and later handshakes. An empty name advertises
// the machine's own name.
func (h *Host) SetName(name string) error {
	name = strings.TrimSpace(name)
	if len(name) > MaxHostNameLen {
		return fmt.Errorf("session: host name is %d bytes, at most %d", len(name), MaxHostNameLen)
	}
	err := config.UpdateHostConfig(h.dir, func(c *config.HostConfig) error {
		c.Name = name
		return nil
	})
	if err != nil {
		return err
	}
	live := h.setLiveName(name)
	if srv := h.srv.Load(); srv != nil {
		srv.SetName(live)
	}
	return nil
}

func (h *Host) setLiveName(name string) string {
	if name == "" {
		name = config.Hostname()
	}
	h.name.Store(&name)
	return name
}

// Fingerprint is the lowercase hex SHA-256 of the host certificate, which
// clients pin.
func (h *Host) Fingerprint() string { return hex.EncodeToString(h.fp[:]) }

// PIN is the pairing PIN to show the user.
func (h *Host) PIN() string {
	h.pinMu.Lock()
	defer h.pinMu.Unlock()
	return h.pin
}

// PairedClients lists the trusted client certificates by fingerprint.
func (h *Host) PairedClients() map[string]PairedClient { return h.pairs.list() }

// ErrNotPaired is a revoke of a fingerprint the host does not trust.
var ErrNotPaired = errors.New("session: no paired client has that fingerprint")

// RevokeClient forgets the paired client with this certificate
// fingerprint (hex) and ends its stream if it is connected; it needs the
// PIN to pair again.
func (h *Host) RevokeClient(fingerprint string) error {
	return h.revoke([]string{strings.ToLower(fingerprint)})
}

// RevokeAllClients forgets every paired client and ends the stream.
func (h *Host) RevokeAllClients() error { return h.revoke(nil) }

func (h *Host) revoke(fps []string) error {
	gone, err := h.pairs.remove(fps)
	h.mu.Lock()
	st := h.cur
	if st != nil {
		fp := st.sess.PeerFingerprint()
		if fps == nil || slices.Contains(fps, hex.EncodeToString(fp[:])) {
			h.cancelFilesLocked()
			h.clearStreamLocked(false)
		} else {
			st = nil
		}
	}
	h.mu.Unlock()
	if st != nil {
		h.stopWithin(st)
	}
	if err != nil {
		return fmt.Errorf("session: could not save revocation: %w", err)
	}
	if fps != nil && len(gone) == 0 {
		return ErrNotPaired
	}
	return nil
}

// LoadPairedClients reads the clients a host with config directory dir
// trusts, for when it is not running.
func LoadPairedClients(dir string) (map[string]PairedClient, error) {
	p, err := loadPairings(filepath.Join(dir, PairedClientsFile))
	if err != nil {
		return nil, err
	}
	return p.clients, nil
}

// RevokePairedClients is Host.RevokeClient, or with fingerprints nil
// RevokeAllClients, for a host that is not running.
func RevokePairedClients(dir string, fingerprints []string) error {
	p, err := loadPairings(filepath.Join(dir, PairedClientsFile))
	if err != nil {
		return err
	}
	for i, fp := range fingerprints {
		fingerprints[i] = strings.ToLower(fp)
	}
	gone, err := p.remove(fingerprints)
	if err == nil && fingerprints != nil && len(gone) == 0 {
		return ErrNotPaired
	}
	return err
}

// ConnectedClient is the certificate fingerprint (hex) of the client
// streaming now, "" without one.
func (h *Host) ConnectedClient() string {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.cur == nil {
		return ""
	}
	fp := h.cur.sess.PeerFingerprint()
	return hex.EncodeToString(fp[:])
}

// MediaPort is the fixed UDP media port, or 0 when each session picks one.
func (h *Host) MediaPort() int { return h.cfg.MediaPort }

// Addr is the control listener's address once started.
func (h *Host) Addr() net.Addr {
	srv := h.srv.Load()
	if srv == nil {
		return nil
	}
	return srv.Addr()
}

// DiscoveryAddr is the discovery socket's address, or nil when off.
func (h *Host) DiscoveryAddr() net.Addr {
	if h.disc == nil {
		return nil
	}
	return h.disc.LocalAddr()
}
