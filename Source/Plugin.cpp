#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <BinaryData.h>
using namespace juce;

// id, nombre, x, y, radio (pixeles de la imagen), valor inicial 0..1
struct K { const char* id; const char* name; int x, y, r; float def; };
static const K knobs[] = {
 {"vol","Volumen",100,372,40,.8f},      {"att","Ataque",56,932,24,.25f},
 {"dec","Decaimiento",136,932,24,.4f},  {"sus","Sosten",219,932,24,.8f},
 {"rel","Liberacion",301,932,24,.3f},   {"vel","Seguimiento de velocidad",386,932,24,.6f},
 {"pre","Pre-Retardo",964,438,26,.15f}, {"size","Tamano",1050,438,26,.7f},
 {"mix","Mezcla reverb",1133,438,26,.3f},{"damp","Amortiguacion",964,529,26,.4f},
 {"width","Ancho reverb",1050,529,26,.9f},{"tone","Brillo (EQ)",1133,529,26,.6f},
 {"chorus","Chorus",1129,224,30,.25f},  {"gain","Ganancia",1249,592,36,.7f},
 {"pan","Panorama",1249,970,24,.5f}};
static const StringArray artics {"Sostenido","Staccato","Pizzicato","Tremolo"};
struct Preset { const char* name; float att,rel,size,mix,tone,chorus; int art; bool legato; };
static const Preset presets[] = {
 {"Solo Violin",.25f,.3f,.7f,.3f,.6f,.15f,0,false}, {"Legato Cinematico",.35f,.45f,.85f,.45f,.55f,.25f,0,true},
 {"Lamento Oscuro",.5f,.55f,.9f,.5f,.25f,.2f,0,true}, {"Epico Brillante",.15f,.35f,.8f,.35f,.85f,.4f,0,false},
 {"Staccato Sala",.02f,.2f,.7f,.3f,.65f,.1f,1,false}, {"Pizzicato",.0f,.25f,.6f,.25f,.6f,.05f,2,false},
 {"Tremolo Tension",.2f,.35f,.8f,.4f,.6f,.2f,3,false}, {"Intimo Cercano",.2f,.25f,.3f,.1f,.5f,.0f,0,false}};

class Proc : public AudioProcessor {
public:
  AudioProcessorValueTreeState s;
  MidiKeyboardState keys;
  Proc() : AudioProcessor(BusesProperties().withOutput("Out", AudioChannelSet::stereo(), true)),
           s(*this, nullptr, "DOP", layout()) {}
  static AudioProcessorValueTreeState::ParameterLayout layout() {
    AudioProcessorValueTreeState::ParameterLayout l;
    for (auto& k : knobs) l.add(std::make_unique<AudioParameterFloat>(ParameterID{k.id,1}, k.name, 0.f, 1.f, k.def));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"art",1}, "Articulacion", artics, 0));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"legato",1}, "Legato", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"porta",1}, "Portamento", false));
    return l;
  }
  float p(const char* id) const { return s.getRawParameterValue(id)->load(); }

  struct Voice { int note=-1; bool held=false, pedal=false; float freq=0, target=0, vel=0, ph1=0, ph2=.37f, age=0; ADSR env; };
  Voice v[16];
  bool sustainPedal=false; float wheel=0, bend=1, vib=0, trem=0, sr=44100;
  IIRFilter body[4], air; Random rnd;
  Reverb reverb; dsp::Chorus<float> chorus;
  dsp::DelayLine<float> pre { 48000 };

  void prepareToPlay(double rate, int block) override {
    sr=(float)rate; keys.reset(); reverb.setSampleRate(rate); reverb.reset();
    for (auto& x : v) { x.env.setSampleRate(rate); x.env.reset(); x.note=-1; }
    const float f[]={285,460,700,2700}, q[]={4,3,2,1.2f}, g[]={2.2f,1.8f,1.5f,2.4f};
    for (int i=0;i<4;++i) { body[i].setCoefficients(IIRCoefficients::makePeakFilter(rate,f[i],q[i],g[i])); body[i].reset(); }
    air.reset();
    chorus.prepare({rate,(uint32)block,2}); chorus.setRate(.8f); chorus.setDepth(.2f); chorus.setCentreDelay(9);
    pre = dsp::DelayLine<float>((int)(rate*.12)+4); pre.prepare({rate,(uint32)block,2});
  }
  void releaseResources() override {}

  void noteOn(int note, float vel) {
    const bool leg=p("legato")>.5f, port=p("porta")>.5f;
    Voice* t=nullptr; float last=0;
    for (auto& x : v) if (x.held) { last=x.freq; if (leg) t=&x; }
    const bool slide = t!=nullptr;
    if (!t) for (auto& x : v) if (!x.env.isActive()) { t=&x; break; }
    if (!t) { t=&v[0]; for (auto& x : v) if (x.age>t->age) t=&x; }
    t->note=note; t->held=true; t->pedal=false; t->vel=vel; t->age=0;
    t->target=(float)MidiMessage::getMidiNoteInHertz(note);
    t->freq = (port && last>0) || slide ? (slide ? t->freq : last) : t->target;
    if (!slide) t->env.noteOn();
  }
  void noteOff(int note) {
    for (auto& x : v) if (x.note==note && x.held) {
      if (sustainPedal) x.pedal=true; else { x.held=false; x.env.noteOff(); } }
  }
  void midi(const MidiMessage& m) {
    if (m.isNoteOn()) noteOn(m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff()) noteOff(m.getNoteNumber());
    else if (m.isPitchWheel()) bend=std::pow(2.f,(m.getPitchWheelValue()-8192)/8192.f*2/12);
    else if (m.isControllerOfType(1)) wheel=m.getControllerValue()/127.f;
    else if (m.isControllerOfType(64)) {
      sustainPedal=m.getControllerValue()>63;
      if (!sustainPedal) for (auto& x : v) if (x.pedal) { x.pedal=x.held=false; x.env.noteOff(); } }
    else if (m.isAllNotesOff() || m.isAllSoundOff()) for (auto& x : v) { x.held=x.pedal=false; x.env.noteOff(); }
  }
  static float blep(float t, float dt) {
    if (t<dt) { t/=dt; return t+t-t*t-1; }
    if (t>1-dt) { t=(t-1)/dt; return t*t+t+t+1; }
    return 0;
  }
  void render(float* out, int from, int to) {
    const int art=(int)p("art"); const bool pz=art==2, st=art==1;
    ADSR::Parameters e { .003f+p("att")*p("att")*2, .02f+p("dec")*2, p("sus"), .03f+p("rel")*p("rel")*4 };
    if (st) e={.01f,.22f,0,.12f};
    if (pz) e={.001f,.5f+p("dec"),0,.3f};
    for (auto& x : v) x.env.setParameters(e);
    const float glide = 1-std::exp(-1/(sr*(p("porta")>.5f ? .09f : .012f)));
    for (int i=from;i<to;++i) {
      vib=std::fmod(vib+5.6f/sr,1.f); trem=std::fmod(trem+11.f/sr,1.f);
      float sum=0;
      for (auto& x : v) {
        if (!x.env.isActive()) continue;
        x.age+=1/sr; x.freq+=(x.target-x.freq)*glide;
        const float depth = pz ? 0 : (.004f+.012f*wheel)*jlimit(0.f,1.f,(x.age-.2f)*2);
        const float dt = x.freq*bend*(1+depth*std::sin(MathConstants<float>::twoPi*vib))/sr;
        x.ph1+=dt; x.ph1-=std::floor(x.ph1); x.ph2+=dt*1.0017f; x.ph2-=std::floor(x.ph2);
        float o = (2*x.ph1-1-blep(x.ph1,dt))*.7f + (2*x.ph2-1-blep(x.ph2,dt))*.3f;
        if (!pz) o+=(rnd.nextFloat()-.5f)*.12f;
        float amp = x.env.getNextSample()*(1-p("vel")*(1-x.vel));
        if (art==3) amp*=.55f+.45f*std::sin(MathConstants<float>::twoPi*trem);
        sum+=o*amp;
      }
      for (auto& f : body) sum=f.processSingleSampleRaw(sum);
      out[i]=air.processSingleSampleRaw(sum)*.16f;
    }
  }
  void processBlock(AudioBuffer<float>& b, MidiBuffer& mb) override {
    ScopedNoDenormals nd;
    const int n=b.getNumSamples(); b.clear(); if (n==0) return;
    keys.processNextMidiBuffer(mb,0,n,true);
    air.setCoefficients(IIRCoefficients::makeLowPass(sr, 1500+p("tone")*p("tone")*10000));
    auto* L=b.getWritePointer(0); auto* R=b.getWritePointer(1);
    int pos=0;
    for (const auto meta : mb) { render(L,pos,meta.samplePosition); pos=meta.samplePosition; midi(meta.getMessage()); }
    render(L,pos,n); b.copyFrom(1,0,b,0,0,n);
    dsp::AudioBlock<float> block(b);
    chorus.setMix(p("chorus")*.7f); chorus.process(dsp::ProcessContextReplacing<float>(block));
    AudioBuffer<float> wet; wet.makeCopyOf(b,true);
    pre.setDelay(p("pre")*.1f*sr);
    for (int c=0;c<2;++c) for (int i=0;i<n;++i) { pre.pushSample(c,wet.getSample(c,i)); wet.setSample(c,i,pre.popSample(c)); }
    Reverb::Parameters r; r.roomSize=p("size"); r.damping=p("damp"); r.width=p("width"); r.wetLevel=.33f; r.dryLevel=0;
    reverb.setParameters(r); reverb.processStereo(wet.getWritePointer(0), wet.getWritePointer(1), n);
    const float mix=p("mix"), g=p("gain")*p("vol")*1.6f, pan=p("pan");
    for (int i=0;i<n;++i) {
      L[i]=std::tanh((L[i]*(1-mix*.5f)+wet.getSample(0,i)*mix*2)*g*jmin(1.f,2-2*pan));
      R[i]=std::tanh((R[i]*(1-mix*.5f)+wet.getSample(1,i)*mix*2)*g*jmin(1.f,2*pan));
    }
  }

  int current=0;
  void set(const char* id, float val) { auto* q=s.getParameter(id); q->setValueNotifyingHost(q->convertTo0to1(val)); }
  int getNumPrograms() override { return numElementsInArray(presets); }
  int getCurrentProgram() override { return current; }
  void setCurrentProgram(int i) override {
    if (!isPositiveAndBelow(i,getNumPrograms())) return;
    current=i; auto& q=presets[i];
    set("att",q.att); set("rel",q.rel); set("size",q.size); set("mix",q.mix); set("tone",q.tone);
    set("chorus",q.chorus); set("art",(float)q.art); set("legato",q.legato); set("porta",q.legato);
  }
  const String getProgramName(int i) override { return presets[i].name; }
  void changeProgramName(int, const String&) override {}
  const String getName() const override { return "DRAGON ORCHESTRAL PRO"; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 6; }
  bool isBusesLayoutSupported(const BusesLayout& l) const override { return l.getMainOutputChannelSet()==AudioChannelSet::stereo(); }
  void getStateInformation(MemoryBlock& d) override {
    auto t=s.copyState(); t.setProperty("program",current,nullptr);
    if (auto x=t.createXml()) copyXmlToBinary(*x,d); }
  void setStateInformation(const void* d, int n) override {
    if (auto x=getXmlFromBinary(d,n)) { auto t=ValueTree::fromXml(*x); current=t.getProperty("program",0); s.replaceState(t); } }
  bool hasEditor() const override { return true; }
  AudioProcessorEditor* createEditor() override;
};

// Dibuja solo el indicador encima de los knobs de la imagen
struct Look : LookAndFeel_V4 {
  void drawRotarySlider(Graphics& g,int x,int y,int w,int h,float pos,float a0,float a1,Slider&) override {
    auto r=Rectangle<int>(x,y,w,h).toFloat().reduced(2); auto c=r.getCentre(); float rad=r.getWidth()/2, a=a0+pos*(a1-a0);
    g.setColour(Colour(0xff151515)); g.fillEllipse(r.reduced(rad*.22f));
    Path arc; arc.addCentredArc(c.x,c.y,rad,rad,0,a0,a,true);
    g.setColour(Colour(0xffff3b20)); g.strokePath(arc,PathStrokeType(3));
    g.setColour(Colours::white); g.drawLine({c.getPointOnCircumference(rad*.25f,a), c.getPointOnCircumference(rad*.72f,a)},2.5f);
  }
};

class Editor : public AudioProcessorEditor {
  Proc& proc; Look look; Image art; Component canvas;
  OwnedArray<Slider> sliders; OwnedArray<AudioProcessorValueTreeState::SliderAttachment> sa;
  ComboBox preset, artic; TextButton legato{"Legato"}, porta{"Portamento"};
  std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> aa;
  std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> la, pa;
  MidiKeyboardComponent kb;
  TooltipWindow tips{this};
public:
  Editor(Proc& pr) : AudioProcessorEditor(pr), proc(pr), kb(pr.keys, MidiKeyboardComponent::horizontalKeyboard) {
    art=ImageCache::getFromMemory(BinaryData::ui_png, BinaryData::ui_pngSize);
    setLookAndFeel(&look); addAndMakeVisible(canvas); canvas.setBounds(0,0,1326,1186);
    for (auto& k : knobs) {
      auto* sl=sliders.add(new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::NoTextBox));
      sl->setTooltip(k.name); sl->setBounds(k.x-k.r,k.y-k.r,k.r*2,k.r*2); sl->setPopupDisplayEnabled(true,false,this);
      canvas.addAndMakeVisible(sl);
      sa.add(new AudioProcessorValueTreeState::SliderAttachment(proc.s,k.id,*sl));
      sl->setDoubleClickReturnValue(true,k.def);
    }
    for (int i=0;i<proc.getNumPrograms();++i) preset.addItem(proc.getProgramName(i),i+1);
    preset.setSelectedId(proc.current+1,dontSendNotification);
    preset.onChange=[this]{ proc.setCurrentProgram(preset.getSelectedId()-1); };
    preset.setBounds(955,25,270,44); canvas.addAndMakeVisible(preset);
    artic.addItemList(artics,1); artic.setBounds(478,80,180,32); canvas.addAndMakeVisible(artic);
    aa=std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(proc.s,"art",artic);
    for (auto* b : {&legato,&porta}) { b->setClickingTogglesState(true); b->setColour(TextButton::buttonOnColourId,Colour(0xffb01810)); canvas.addAndMakeVisible(b); }
    legato.setBounds(190,324,162,45); porta.setBounds(190,384,162,45);
    la=std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.s,"legato",legato);
    pa=std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.s,"porta",porta);
    kb.setBounds(40,1032,1246,135); kb.setAvailableRange(36,103); kb.setKeyWidth(1246/40.f); canvas.addAndMakeVisible(kb);
    canvas.setTransform(AffineTransform::scale(.72f)); setSize(955,854);
  }
  ~Editor() override { setLookAndFeel(nullptr); }
  void paint(Graphics& g) override { g.drawImage(art, getLocalBounds().toFloat()); }
};
AudioProcessorEditor* Proc::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Proc(); }
