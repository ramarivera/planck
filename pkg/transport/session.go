package transport

import (
	"context"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"sync"
	"sync/atomic"
	"time"

	"github.com/planckdotgg/planck/pkg/fec"
	"github.com/planckdotgg/planck/pkg/ratectl"
	"github.com/planckdotgg/planck/pkg/wire"
	"github.com/quic-go/quic-go"
)

var (
	ErrWrongRole      = errors.New("transport: not allowed in this session role")
	ErrNoPeer         = errors.New("transport: media peer address not known yet")
	ErrClosed         = errors.New("transport: session closed")
	ErrTooBig         = errors.New("transport: payload does not fit one media datagram")
	ErrControlBacklog = errors.New("transport: control send queue full")
	// ErrPeerUnsupported: the peer's Hello did not offer the feature.
	ErrPeerUnsupported = errors.New("transport: peer does not support this")
)

const (
	defaultPingInterval = 250 * time.Millisecond
	probeInterval       = 20 * time.Millisecond
	minPLIInterval      = 100 * time.Millisecond
	sentRingSize        = 256
	// redundantInputFor is how long after the client last saw a media
	// datagram go missing it sends each input event twice.
	redundantInputFor = 2 * time.Second
	// redundantInputAge bounds how old an event may be to go out again.
	redundantInputAge = 100 * time.Millisecond
)

// VideoSlice is one rebuilt slice. Data is valid only during the callback.
type VideoSlice struct {
	Info      wire.VideoInfo
	Index     int
	Data      []byte
	Recovered bool
}

// Handlers receive media and control messages. Media handlers run on the
// session's receive goroutine and Control on its control goroutine; byte
// slices are valid only during the call. Handlers must not call Close
// synchronously. Nil handlers are skipped.
type Handlers struct {
	VideoSlice func(VideoSlice)
	VideoFrame func(info wire.VideoInfo, frame []byte)
	Audio      func(h wire.AudioHeader, opus []byte)
	// Mic receives the client's microphone (host only). Setting it offers
	// wire.FeatureMic.
	Mic func(h wire.AudioHeader, payload []byte)
	// Input receives the client's input (host only), with the session it
	// came on.
	Input      func(s *Session, in wire.Input)
	InputState func(*Session, *wire.InputState)
	InputSync  bool
	Rumble     func(r wire.Rumble)
	Control    func(m wire.Message)
	// Clipboard receives the peer's clipboard items on their own goroutine;
	// the item is the handler's to keep. Setting it offers
	// wire.FeatureClipboard.
	Clipboard     func(c *wire.Clip)
	FilesDisabled bool
	FileControl   func(*Session, wire.Message)
	FileStream    func(*Session, wire.FileHeader, *quic.ReceiveStream)
}

// features are the Hello bits a side with these handlers offers.
func (h Handlers) features() uint32 {
	f := wire.FeaturePeerState
	if h.FilesDisabled {
		f |= wire.FeatureFilesDisabled
	} else if h.FileControl != nil {
		f |= wire.FeatureFileTransfer
	}
	if h.InputState != nil || h.InputSync {
		f |= wire.FeatureInputSync
	}
	if h.Clipboard != nil {
		f |= wire.FeatureClipboard
	}
	return f
}

// SessionStats are cumulative counters.
type SessionStats struct {
	PacketsSent      uint64
	PacketsReceived  uint64
	AuthFailures     uint64
	SimulatedDrops   uint64
	FramesComplete   uint64
	FramesLost       uint64
	SlicesRecovered  uint64
	PLIsSent         uint64
	PLIsReceived     uint64
	FeedbackReceived uint64
	// InputResent counts the client's redundant input copies, and
	// InputDuplicates the copies the host dropped.
	InputResent     uint64
	InputDuplicates uint64
	// FramesPartial counts intra frames handed on with chunks missing.
	FramesPartial uint64
	// ClipboardSent and ClipboardReceived count clipboard items;
	// ClipboardRefused counts received items dropped for their size, hash
	// or format.
	ClipboardSent     uint64
	ClipboardReceived uint64
	ClipboardRefused  uint64
	// ShardsExpected and ShardsReceived count a client's video shards
	// before FEC, as each frame leaves the reassembly window: the loss the
	// host's parity is sized for.
	ShardsExpected, ShardsReceived uint64
}

type sentFrame struct {
	id    uint32
	at    int64
	bytes int
	valid bool
}

// Session is one authenticated host-client stream: a QUIC control stream
// plus an AEAD-sealed UDP media socket. The host sends video, audio and
// rumble and receives input and feedback; the client the reverse.
type Session struct {
	enableControl func()
	isHost        bool
	conn          *quic.Conn
	ctrl          *quic.Stream
	ctrlOut       chan wire.Message
	id            uint64
	cfg           atomic.Pointer[wire.SessionConfig]
	shardSize     int
	maxDgram      int
	identity      string
	peerFP        [32]byte
	h             Handlers
	// peerFeatures are the wire.Feature bits of the peer's Hello.
	peerFeatures uint32
	peerName     string
	peerCaps     []byte
	profile      []byte
	// refInv: both ends offered wire.FeatureRefInvalidate.
	refInv bool
	// intra marks a PyroWave stream: every frame decodes alone, so a lost
	// chunk is delivered as zeros instead of costing a keyframe.
	intra atomic.Bool

	udp      *net.UDPConn
	sockBufs SocketBuffers
	sealMu   sync.Mutex
	sealer   *Sealer
	peer     netip.AddrPort
	havePeer bool
	impair   *Impairer
	// train batches video datagrams into send-offload calls; it is
	// flushed before any other datagram goes out, so sequence numbers
	// leave in order.
	train   trainWriter
	txBuf   []byte
	pingSeq uint32
	// lastInput is the client's previous input event and when it went out,
	// sent again ahead of the next one while loss is recent.
	lastInput   wire.Input
	lastInputAt int64
	// lossAt is when the client last saw a frame miss a datagram.
	lossAt atomic.Int64

	opener   *Opener
	rxBuf    []byte
	lastFrom netip.AddrPort
	inputs   seqWindow

	videoMu   sync.Mutex
	enc       *fec.Encoder
	emitVideo func([]byte) error
	policy    *fec.Policy
	pol       policies
	pacing    Pacing
	pacer     Pacer
	// pacedID is the frame the pacer's rate was set for.
	pacedID uint32
	paced   bool

	ringMu sync.Mutex
	sent   [sentRingSize]sentFrame

	rcMu     sync.Mutex
	rc       *ratectl.Controller
	target   atomic.Int64
	keyframe atomic.Bool

	dec       *fec.Decoder
	frameBuf  []byte
	finRecv   int
	finSent   int
	finLost   bool
	finID     uint32
	hasFin    bool
	lastPLI   int64
	sentPLI   bool
	pendingFB bool

	pendingInfo   wire.VideoInfo
	hasPending    bool
	lastDelivered uint32
	delivered     bool

	firstSeen [sentRingSize]struct {
		id uint32
		at int64
	}

	clock        ClockEstimator
	pingInterval time.Duration

	stats struct {
		sent, recv, authFail, simDrop, complete, lost, recovered, pliSent, pliRecv, feedback, inputResent, inputDup, partial atomic.Uint64
		clipSent, clipRecv, clipRefused                                                                                      atomic.Uint64
	}
	shards shardCount

	clipMu    sync.Mutex
	clipOut   *quic.SendStream
	fileSlots chan struct{}

	peerState atomic.Pointer[wire.PeerState]

	// serveProbes answers a client's ProbeRequest (host only); probing is
	// set while a train goes out. probe is the client's train waiting for
	// its datagrams, and pongTap hears round trips while Ping runs.
	serveProbes bool
	probing     atomic.Bool
	probeMu     sync.Mutex
	probeSeq    uint32
	probe       atomic.Pointer[probeCollector]
	pongTap     atomic.Pointer[chan time.Duration]

	mediaUp     chan struct{}
	mediaUpOnce sync.Once
	done        chan struct{}
	closeOnce   sync.Once
	errMu       sync.Mutex
	err         error
	wg          sync.WaitGroup
}

type sessionParams struct {
	isHost       bool
	conn         *quic.Conn
	ctrl         *quic.Stream
	ready        wire.SessionReady
	maxDgram     int
	identity     string
	peerFP       [32]byte
	handlers     Handlers
	udp          *net.UDPConn
	peer         netip.AddrPort
	pingInterval time.Duration
	simLoss      float64
	rate         ratectl.Config
	path         ratectl.Path
	fecPolicy    *fec.Policy
	parity       ParityProfile
	peerFeatures uint32
	peerName     string
	peerCaps     []byte
	profile      []byte
	refInv       bool
	serveProbes  bool
}

func newSession(p sessionParams) (*Session, error) {
	tlsState := p.conn.ConnectionState().TLS
	keys, err := deriveMediaKeysV1(tlsState.ExportKeyingMaterial)
	if err != nil {
		return nil, err
	}
	sendKey, recvKey := keys.ClientToServer, keys.ServerToClient
	if p.isHost {
		sendKey, recvKey = recvKey, sendKey
	}
	sealer, err := NewSealer(sendKey)
	if err != nil {
		return nil, err
	}
	opener, err := NewOpener(recvKey)
	if err != nil {
		return nil, err
	}
	if p.pingInterval <= 0 {
		p.pingInterval = defaultPingInterval
	}
	s := &Session{
		isHost:       p.isHost,
		conn:         p.conn,
		ctrl:         p.ctrl,
		ctrlOut:      make(chan wire.Message, 64),
		id:           p.ready.SessionID,
		shardSize:    int(p.ready.ShardSize),
		maxDgram:     p.maxDgram,
		identity:     p.identity,
		peerFP:       p.peerFP,
		h:            p.handlers,
		peerFeatures: p.peerFeatures,
		fileSlots:    make(chan struct{}, 2),
		refInv:       p.refInv,
		serveProbes:  p.serveProbes,
		peerName:     p.peerName,
		peerCaps:     p.peerCaps,
		profile:      p.profile,
		udp:          p.udp,
		sealer:       sealer,
		opener:       opener,
		peer:         p.peer,
		havePeer:     p.peer.IsValid(),
		train:        newTrainWriter(p.udp),
		txBuf:        make([]byte, p.maxDgram),
		rxBuf:        make([]byte, 64<<10),
		pingInterval: p.pingInterval,
		mediaUp:      make(chan struct{}),
		done:         make(chan struct{}),
	}
	// A refusal of every size leaves the kernel's default buffers, which
	// SocketBuffers reports.
	s.sockBufs, _ = sizeSocketBuffers(s.udp)
	if p.simLoss > 0 {
		s.impair = NewImpairer(Impairment{Loss: p.simLoss, Seed: p.ready.SessionID | 1}, p.maxDgram, s.writeLocked)
	}
	s.cfg.Store(&p.ready.Config)
	s.intra.Store(p.ready.Config.Codec == wire.CodecPyroWave)
	if s.isHost {
		s.enc = fec.NewEncoder(s.shardSize, AEADHeaderLen, AEADTagLen)
		s.emitVideo = s.sendPaced
		s.pacing = DefaultPacing
		s.policy = p.fecPolicy
		if s.policy == nil {
			s.policy = fec.NewPolicy()
		}
		s.pol = newPolicies(s.policy, p.parity)
		s.rc = ratectl.New(p.rate)
		s.rc.SetPath(p.path)
		s.target.Store(int64(s.rc.TargetKbps()))
	} else {
		s.dec = fec.NewDecoder(s.shardSize, s.onFrameFinal)
	}
	return s, nil
}

// EnableControl releases application control messages after admission.
// Transport messages and media setup do not need the application handler.
func (s *Session) EnableControl() {
	if s.enableControl != nil {
		s.enableControl()
	}
}

func (s *Session) start() {
	if s.h.Clipboard != nil || s.h.FileStream != nil {
		s.wg.Go(s.uniAcceptLoop)
	}
	s.wg.Add(5)
	go s.recvLoop()
	go s.pingLoop()
	go s.ctrlReadLoop()
	go s.ctrlWriteLoop()
	go func() {
		defer s.wg.Done()
		select {
		case <-s.conn.Context().Done():
			s.shutdown(fmt.Errorf("transport: control connection closed: %w", context.Cause(s.conn.Context())))
		case <-s.done:
		}
	}()
}

// waitMedia blocks until the first authenticated media packet arrives.
func (s *Session) waitMedia(timeout time.Duration) error {
	t := time.NewTimer(timeout)
	defer t.Stop()
	select {
	case <-s.mediaUp:
		return nil
	case <-s.done:
		return s.Err()
	case <-t.C:
		return errors.New("transport: media path did not come up")
	}
}

func (s *Session) ID() uint64                  { return s.id }
func (s *Session) Config() wire.SessionConfig  { return *s.cfg.Load() }
func (s *Session) ShardSize() int              { return s.shardSize }
func (s *Session) MaxDatagram() int            { return s.maxDgram }
func (s *Session) PeerName() string            { return s.peerName }
func (s *Session) PeerFeatures() uint32        { return s.peerFeatures }
func (s *Session) Identity() string            { return s.identity }
func (s *Session) PeerFingerprint() [32]byte   { return s.peerFP }
func (s *Session) Clock() *ClockEstimator      { return &s.clock }
func (s *Session) RTT() time.Duration          { return s.clock.RTT() }
func (s *Session) Done() <-chan struct{}       { return s.done }
func (s *Session) RemoteControlAddr() net.Addr { return s.conn.RemoteAddr() }

// RefInvalidation reports whether both ends offered
// wire.FeatureRefInvalidate: lost frames are recovered with RefInvalidate
// and Recovery frames, not keyframes.
func (s *Session) RefInvalidation() bool { return s.refInv }

// SocketBuffers are the media socket's buffer sizes the kernel granted.
func (s *Session) SocketBuffers() SocketBuffers { return s.sockBufs }

// PeerState is the last wire.PeerState the peer sent, or the zero value.
func (s *Session) PeerState() wire.PeerState {
	if ps := s.peerState.Load(); ps != nil {
		return *ps
	}
	return wire.PeerState{}
}

// TargetBitrateKbps is the rate controller's current target (host only).
func (s *Session) TargetBitrateKbps() int { return int(s.target.Load()) }

// KeyframeRequested reports and clears a pending keyframe request, raised by
// a client PLI or by the rate controller after a lost frame (host only).
func (s *Session) KeyframeRequested() bool { return s.keyframe.Swap(false) }

// FECLoss is the smoothed pre-FEC loss estimate driving parity (host only).
func (s *Session) FECLoss() float64 {
	if s.policy == nil {
		return 0
	}
	return s.policy.Loss()
}

// SetPath applies a new path's bitrate ceiling (host only).
func (s *Session) SetPath(p ratectl.Path) {
	if s.rc == nil {
		return
	}
	s.rcMu.Lock()
	s.rc.SetPath(p)
	s.target.Store(int64(s.rc.TargetKbps()))
	s.rcMu.Unlock()
}

// SetStream moves the session to a stream settled mid-session: Config
// says what it carries from now on. On a host, the rate controller takes
// its cap and start rate (zero keeps the old ones, as for ResolveResult)
// and the parity its floors.
func (s *Session) SetStream(cfg wire.SessionConfig, startKbps, maxKbps int, parity ParityProfile) {
	s.cfg.Store(&cfg)
	s.intra.Store(cfg.Codec == wire.CodecPyroWave)
	if !s.isHost {
		return
	}
	if cfg.BitrateKbps > 0 && (maxKbps <= 0 || maxKbps > int(cfg.BitrateKbps)) {
		maxKbps = int(cfg.BitrateKbps)
	}
	s.videoMu.Lock()
	s.pol = newPolicies(s.policy, parity)
	s.videoMu.Unlock()
	s.rcMu.Lock()
	s.rc.SetLimits(maxKbps, startKbps)
	s.target.Store(int64(s.rc.TargetKbps()))
	s.rcMu.Unlock()
}

func (s *Session) Stats() SessionStats {
	out := SessionStats{
		PacketsSent:      s.stats.sent.Load(),
		PacketsReceived:  s.stats.recv.Load(),
		AuthFailures:     s.stats.authFail.Load(),
		SimulatedDrops:   s.stats.simDrop.Load(),
		FramesComplete:   s.stats.complete.Load(),
		FramesLost:       s.stats.lost.Load(),
		SlicesRecovered:  s.stats.recovered.Load(),
		PLIsSent:         s.stats.pliSent.Load(),
		PLIsReceived:     s.stats.pliRecv.Load(),
		FeedbackReceived: s.stats.feedback.Load(),
		InputResent:      s.stats.inputResent.Load(),
		InputDuplicates:  s.stats.inputDup.Load(),
		FramesPartial:    s.stats.partial.Load(),

		ClipboardSent:     s.stats.clipSent.Load(),
		ClipboardReceived: s.stats.clipRecv.Load(),
		ClipboardRefused:  s.stats.clipRefused.Load(),
	}
	out.ShardsExpected, out.ShardsReceived = s.shards.load()
	return out
}

// SendVideoFrame sends a whole encoded frame, split into info.SliceCount
// slices (the session's configured count if zero).
func (s *Session) SendVideoFrame(info wire.VideoInfo, frame []byte) error {
	if !s.isHost {
		return ErrWrongRole
	}
	if info.SliceCount == 0 {
		info.SliceCount = max(s.cfg.Load().Slices, 1)
	}
	s.videoMu.Lock()
	defer s.videoMu.Unlock()
	s.paceFrame(info, len(frame))
	_, err := s.enc.EncodeFrame(info, frame, s.policyFor(info), s.emitVideo)
	err = errors.Join(err, s.flushTrain())
	s.recordSent(info.FrameID, len(frame))
	return err
}

// SendVideoSlice sends one slice as soon as the encoder produces it, for
// sub-frame streaming. info.SliceCount must be the frame's final count.
func (s *Session) SendVideoSlice(info wire.VideoInfo, slice int, data []byte) error {
	if !s.isHost {
		return ErrWrongRole
	}
	s.videoMu.Lock()
	defer s.videoMu.Unlock()
	// The first slice stands for the frame's size.
	s.paceFrame(info, len(data)*max(int(info.SliceCount), 1))
	_, err := s.enc.EncodeSlice(info, slice, data, s.policyFor(info), s.emitVideo)
	err = errors.Join(err, s.flushTrain())
	s.recordSent(info.FrameID, len(data))
	return err
}

// SetPacing changes how video datagrams are spread over each frame's
// interval (host only); the zero Pacing sends them unpaced.
func (s *Session) SetPacing(p Pacing) {
	s.videoMu.Lock()
	s.pacing, s.paced = p, false
	s.videoMu.Unlock()
}

// paceFrame sets the pacer's rate for the frame of info, once a frame.
// Call it with videoMu held.
func (s *Session) paceFrame(info wire.VideoInfo, size int) {
	if s.paced && s.pacedID == info.FrameID {
		return
	}
	s.paced, s.pacedID = true, info.FrameID
	r := s.pacing.rate(size, info.Keyframe, int(s.cfg.Load().FPS), int(s.target.Load()))
	s.pacer.SetRate(r, s.pacing.BurstDatagrams*s.maxDgram)
}

// sendPaced seals a video datagram into the send train once the pacer
// lets it go. A train goes out before the pacer sleeps, and at the end of
// each video send call.
func (s *Session) sendPaced(pkt []byte) error {
	if until := s.pacer.Reserve(len(pkt) + AEADTagLen); until != 0 {
		if err := s.flushTrain(); err != nil {
			return err
		}
		SleepUntilMono(until)
	}
	s.sealMu.Lock()
	defer s.sealMu.Unlock()
	if !s.havePeer {
		return ErrNoPeer
	}
	sealed := s.sealer.Seal(pkt, pkt[AEADHeaderLen:])
	if s.impair != nil {
		return s.impairLocked(sealed)
	}
	n, err := s.train.add(sealed, s.peer)
	s.stats.sent.Add(uint64(n))
	return err
}

func (s *Session) flushTrain() error {
	s.sealMu.Lock()
	n, err := s.train.flush(s.peer)
	s.sealMu.Unlock()
	s.stats.sent.Add(uint64(n))
	return err
}

func (s *Session) recordSent(id uint32, n int) {
	now := Mono()
	s.ringMu.Lock()
	f := &s.sent[id%sentRingSize]
	if !f.valid || f.id != id {
		*f = sentFrame{id: id, valid: true}
	}
	f.at = now
	f.bytes += n
	s.ringMu.Unlock()
}

// FirstArrival is when the first datagram of a recent frame was read
// (client only). Call it from a media handler.
func (s *Session) FirstArrival(id uint32) int64 {
	if fs := s.firstSeen[id%sentRingSize]; fs.id == id {
		return fs.at
	}
	return 0
}

func (s *Session) lookupSent(id uint32) (sentFrame, bool) {
	s.ringMu.Lock()
	f := s.sent[id%sentRingSize]
	s.ringMu.Unlock()
	return f, f.valid && f.id == id
}
