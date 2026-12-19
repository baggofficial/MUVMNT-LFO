#pragma once
#include <juce_core/juce_core.h>

// Talks to the Max for Live companion (MaxForLive/companion.js) over UDP on this computer only. Only used inside Ableton Live.
// Live has no way to hand a plug-in a number, so the companion asks, one instance at a time, "which of you is this device?":
// the instance briefly reports a distinctive latency and the companion sees which device in Live's Set changed. After that
// the companion sends that instance its correction directly.
//
// Messages are one line of text each. To the plug-ins (port toPlugins):
//   mvl who                      every instance answers with a hello
//   mvl probe <id> <samples>     report this latency to the host (renewed or it lapses after probeLapseMs)
//   mvl end <id>                 stop reporting it (id 0 = all instances)
//   mvl pdc <id> <samples>       the correction for this instance (renewed or it lapses after pdcLapseMs)
// From the plug-ins (port toCompanion):
//   mvl hello <id> <ownLatency>
namespace LiveLink
{
constexpr int toPlugins = 47431, toCompanion = 47432;
constexpr juce::uint32 probeLapseMs = 2500, pdcLapseMs = 4000;
constexpr int maxProbeSamples = 4096;

struct Message
{
    enum Kind { none, who, probe, end, pdc } kind = none;
    juce::uint32 id = 0;
    int samples = 0;
};

inline Message parse(const juce::String& text)
{
    auto words = juce::StringArray::fromTokens(text.trim(), " ", "");
    Message m;
    if (words.size() < 2 || words[0] != "mvl") return m;
    auto number = [&](int i, juce::int64 lo, juce::int64 hi, bool& ok)
    {
        const auto s = words[i];
        ok = ok && s.isNotEmpty() && s.containsOnly("0123456789");
        return ok ? juce::jlimit(lo, hi, s.getLargeIntValue()) : juce::int64(0);
    };
    bool ok = true;
    if (words[1] == "who" && words.size() == 2) m.kind = Message::who;
    else if (words[1] == "probe" && words.size() == 4)
    {
        m.id = (juce::uint32) number(2, 0, 0x7fffffff, ok);
        m.samples = (int) number(3, 0, maxProbeSamples, ok);
        m.kind = ok && m.id != 0 ? Message::probe : Message::none;
    }
    else if (words[1] == "end" && words.size() == 3)
    {
        m.id = (juce::uint32) number(2, 0, 0x7fffffff, ok);
        m.kind = ok ? Message::end : Message::none;
    }
    else if (words[1] == "pdc" && words.size() == 4)
    {
        m.id = (juce::uint32) number(2, 0, 0x7fffffff, ok);
        m.samples = (int) number(3, 0, 1048576, ok);
        m.kind = ok && m.id != 0 ? Message::pdc : Message::none;
    }
    return m;
}

// One plug-in instance. Called on the hub's thread: only store numbers, never touch audio or the editor.
class Client
{
public:
    virtual ~Client() = default;
    virtual juce::uint32 linkId() const = 0;
    virtual int linkOwnLatency() const = 0;
    virtual void linkProbe(int samples) = 0; // -1 ends it
    virtual void linkPdc(int samples) = 0;
};

// One per host process, shared by every instance. Binds to this computer's loopback address only.
class Hub : private juce::Thread
{
public:
    Hub() : juce::Thread("MUVMNT Live link")
    {
        socket.setEnablePortReuse(false); // a second host process must not share this port
        if (socket.bindToPort(toPlugins, "127.0.0.1")) startThread();
    }
    ~Hub() override
    {
        signalThreadShouldExit();
        socket.shutdown();
        stopThread(1000);
    }

    void add(Client* c)
    {
        const juce::ScopedLock lock(mutex);
        clients.addIfNotAlreadyThere(c);
        hello(*c);
    }
    void remove(Client* c) { const juce::ScopedLock lock(mutex); clients.removeFirstMatchingValue(c); }
    bool isListening() const { return isThreadRunning(); }

    // Every message goes through here, from the socket or from a test.
    void handle(const Message& m)
    {
        const juce::ScopedLock lock(mutex);
        for (auto* c : clients)
        {
            if (m.kind == Message::who) hello(*c);
            else if (m.kind == Message::end && (m.id == 0 || m.id == c->linkId())) c->linkProbe(-1);
            else if (m.id == c->linkId())
            {
                if (m.kind == Message::probe) c->linkProbe(m.samples);
                else if (m.kind == Message::pdc) c->linkPdc(m.samples);
            }
        }
    }

private:
    void hello(Client& c)
    {
        const auto text = "mvl hello " + juce::String(c.linkId()) + " " + juce::String(c.linkOwnLatency());
        const auto utf8 = text.toRawUTF8();
        socket.write("127.0.0.1", toCompanion, utf8, (int) std::strlen(utf8));
    }

    void run() override
    {
        char buffer[256];
        while (! threadShouldExit())
        {
            if (socket.waitUntilReady(true, 200) != 1) continue;
            juce::String from;
            int port = 0;
            const int n = socket.read(buffer, (int) sizeof(buffer) - 1, false, from, port);
            if (n <= 0) continue;
            buffer[n] = 0;
            handle(parse(juce::String::fromUTF8(buffer, n)));
        }
    }

    juce::DatagramSocket socket { false };
    juce::CriticalSection mutex;
    juce::Array<Client*> clients;
};
} // namespace LiveLink
