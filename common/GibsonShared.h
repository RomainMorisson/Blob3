/*
  GibsonShared.h  (v3)
  --------------------
  Couche IPC commune aux plugins SENDER et RECEIVER.

  Principe : un fichier mappé en mémoire contient 64 "slots" de piste.
  Chaque Sender réclame un slot et y écrit ses analyses ~30 fois/s.
  Le Receiver lit tous les slots à 60 fps. Synchronisation par SEQLOCK
  (aucun mutex, writer jamais bloqué).

  v3 :
   - chemin FIXE et commun (/Users/Shared sous macOS) : indispensable si
     l'hôte isole les plugins dans des processus au dossier temp privé
   - chaque échec (dossier, fichier, mmap, slot) produit un message
     d'erreur lisible, affiché dans les GUIs
   - lecture protégée par un flag atomique : le thread OpenGL du Receiver
     ne touche jamais une mémoire en cours de (re)connexion
*/

#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <array>

#if JUCE_MAC || JUCE_LINUX
 #include <sys/stat.h>
#endif

namespace gibson
{

constexpr uint32_t kMagic     = 0x47425331;   // "GBS1"
constexpr uint32_t kVersion   = 1;
constexpr int      kMaxTracks = 64;           // nb max de Senders simultanés
constexpr int      kNumBands  = 96;           // bandes log 30 Hz .. 18 kHz
constexpr int      kNameLen   = 64;
constexpr juce::int64 kStaleMs = 1500;        // slot mort après 1.5 s sans écriture

//==============================================================================
/** Données publiées par un Sender (POD, copiable d'un bloc). */
struct TrackData
{
    char  name[kNameLen] {};
    float colour[3]  { 1.0f, 1.0f, 1.0f };
    float pan         = 0.0f;   // -1 (G) .. +1 (D)
    float rms         = 0.0f;   // linéaire 0..1
    float peak        = 0.0f;
    float correlation = 1.0f;   // corrélation de phase L/R, -1..+1
    float spectrum[kNumBands] {}; // magnitudes normalisées 0..1 (échelle dB)
};

/** Un slot = un Sender actif. */
struct TrackSlot
{
    std::atomic<uint32_t>     seq        { 0 };  // seqlock (impair = écriture)
    std::atomic<uint32_t>     ownerId    { 0 };  // 0 = libre
    std::atomic<juce::int64>  lastWriteMs{ 0 };  // heartbeat
    TrackData                 data;
};

struct SharedLayout
{
    std::atomic<uint32_t> magic { 0 };
    uint32_t              version = 0;
    TrackSlot             slots[kMaxTracks];
};

static_assert (std::atomic<uint32_t>::is_always_lock_free,
               "les atomics doivent etre lock-free pour l'IPC");

//==============================================================================
/** Ouvre/crée le fichier mappé partagé. Toute erreur est décrite dans lastError. */
class SharedMemory
{
public:
    bool open()
    {
        lastError.clear();

        // Verrou inter-process uniquement pour la CREATION (jamais en RT)
        juce::InterProcessLock creationLock ("GibsonVisualizer_Create");
        juce::InterProcessLock::ScopedLockType sl (creationLock);

        const auto f   = computeFile();
        const auto dir = f.getParentDirectory();

        if (! dir.isDirectory() && ! dir.createDirectory())
        {
            lastError = "impossible de creer le dossier " + dir.getFullPathName();
            return false;
        }
      #if JUCE_MAC || JUCE_LINUX
        ::chmod (dir.getFullPathName().toRawUTF8(), 0777);
      #endif

        if (! f.existsAsFile() || f.getSize() < (juce::int64) sizeof (SharedLayout))
        {
            f.deleteFile();
            juce::FileOutputStream out (f);
            if (! out.openedOk())
            {
                lastError = "impossible de creer " + f.getFullPathName();
                return false;
            }
            juce::MemoryBlock zeros (sizeof (SharedLayout), true);
            out.write (zeros.getData(), zeros.getSize());
            out.flush();
        }
      #if JUCE_MAC || JUCE_LINUX
        ::chmod (f.getFullPathName().toRawUTF8(), 0666);
      #endif

        map = std::make_unique<juce::MemoryMappedFile> (f, juce::MemoryMappedFile::readWrite);
        if (map->getData() == nullptr || map->getSize() < sizeof (SharedLayout))
        {
            lastError = "echec du mapping memoire de " + f.getFullPathName();
            map.reset();
            return false;
        }

        layout = static_cast<SharedLayout*> (map->getData());
        uint32_t expected = 0;
        layout->magic.compare_exchange_strong (expected, kMagic);
        layout->version = kVersion;
        return true;
    }

    SharedLayout* get() const noexcept  { return layout; }

    /** Chemin du fichier partagé — fonction PURE (aucune création ici). */
    static juce::File computeFile()
    {
      #if JUCE_MAC
        // Chemin absolu hors sandbox, identique pour tous les processus :
        // /Users/Shared est inscriptible par tous sous macOS.
        juce::File dir ("/Users/Shared/GibsonVisualizer");
      #elif JUCE_WINDOWS
        auto dir = juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
                     .getChildFile ("GibsonVisualizer");
      #else
        juce::File dir ("/dev/shm/GibsonVisualizer");
        if (! dir.getParentDirectory().isDirectory())
            dir = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                    .getChildFile (".GibsonVisualizer");
      #endif
        return dir.getChildFile ("GibsonVisualizer.shm");
    }

    juce::String lastError;

private:
    std::unique_ptr<juce::MemoryMappedFile> map;
    SharedLayout* layout = nullptr;
};

//==============================================================================
/** Côté SENDER : réclame un slot et publie (thread message uniquement). */
class TrackWriter
{
public:
    ~TrackWriter() { release(); }

    /** Peut être rappelé : sert de "reconnexion" automatique. */
    bool attach()
    {
        lastError.clear();
        if (slotIndex >= 0)
            return true;

        if (! shm.open())
        {
            lastError = shm.lastError;
            return false;
        }

        myId = (uint32_t) (juce::Random::getSystemRandom().nextInt64() | 1); // jamais 0
        if (! claimSlot())
        {
            lastError = "aucun slot libre (64 pistes max)";
            return false;
        }
        return true;
    }

    bool isAttached() const noexcept   { return slotIndex >= 0; }
    int  getSlotIndex() const noexcept { return slotIndex; }
    juce::String getError() const      { return lastError; }

    /** Écriture seqlock : jamais bloquante. */
    void publish (const TrackData& d)
    {
        if (slotIndex < 0) return;
        auto& s = shm.get()->slots[(size_t) slotIndex];

        const auto v = s.seq.load (std::memory_order_relaxed);
        s.seq.store (v + 1, std::memory_order_release);        // impair -> écriture
        std::atomic_thread_fence (std::memory_order_release);
        s.data = d;
        std::atomic_thread_fence (std::memory_order_release);
        s.seq.store (v + 2, std::memory_order_release);        // pair -> stable
        s.lastWriteMs.store (juce::Time::currentTimeMillis(), std::memory_order_release);
    }

    void release()
    {
        if (slotIndex >= 0 && shm.get() != nullptr)
        {
            auto& s = shm.get()->slots[(size_t) slotIndex];
            uint32_t me = myId;
            s.ownerId.compare_exchange_strong (me, 0u);
        }
        slotIndex = -1;
    }

private:
    bool claimSlot()
    {
        auto* l = shm.get();
        const auto now = juce::Time::currentTimeMillis();

        // passe 0 : slots libres ; passe 1 : slots périmés (plugin crashé)
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < kMaxTracks; ++i)
            {
                auto& s = l->slots[(size_t) i];
                uint32_t owner = s.ownerId.load (std::memory_order_acquire);

                const bool free  = (owner == 0);
                const bool stale = (owner != 0 && now - s.lastWriteMs.load() > kStaleMs);

                if ((pass == 0 && free) || (pass == 1 && stale))
                    if (s.ownerId.compare_exchange_strong (owner, myId))
                    {
                        slotIndex = i;
                        s.lastWriteMs.store (now);
                        return true;
                    }
            }
        return false;
    }

    SharedMemory shm;
    juce::String lastError;
    uint32_t myId = 0;
    int slotIndex = -1;
};

//==============================================================================
/** Côté RECEIVER : snapshots cohérents de tous les slots actifs.
    attach() sur le thread message ; readAll() depuis n'importe quel thread. */
class MixReader
{
public:
    struct Snapshot
    {
        bool      active = false;
        int       slot   = -1;
        TrackData data;
    };

    bool attach()
    {
        const bool ok = shm.open();
        if (! ok) lastError = shm.lastError;
        attached.store (ok, std::memory_order_release);
        return ok;
    }

    bool isAttached() const noexcept { return attached.load (std::memory_order_acquire); }
    juce::String getError() const    { return lastError; }
    static juce::String getPath()    { return SharedMemory::computeFile().getFullPathName(); }

    /** Copie tous les slots vivants. Retourne le nombre de pistes actives. */
    int readAll (std::array<Snapshot, kMaxTracks>& out)
    {
        if (! isAttached())
            return 0;

        int count = 0;
        auto* l = shm.get();
        const auto now = juce::Time::currentTimeMillis();

        for (int i = 0; i < kMaxTracks; ++i)
        {
            auto& s   = l->slots[(size_t) i];
            auto& dst = out[(size_t) i];
            dst.active = false;
            dst.slot   = i;

            if (s.ownerId.load (std::memory_order_acquire) == 0)                   continue;
            if (now - s.lastWriteMs.load (std::memory_order_acquire) > kStaleMs)   continue;

            for (int attempt = 0; attempt < 4; ++attempt)
            {
                const auto s1 = s.seq.load (std::memory_order_acquire);
                if (s1 & 1u) continue;                       // écriture en cours
                std::atomic_thread_fence (std::memory_order_acquire);
                dst.data = s.data;
                std::atomic_thread_fence (std::memory_order_acquire);
                if (s.seq.load (std::memory_order_acquire) == s1)
                {
                    dst.active = true;
                    ++count;
                    break;
                }
            }
        }
        return count;
    }

private:
    SharedMemory shm;
    juce::String lastError;
    std::atomic<bool> attached { false };
};

} // namespace gibson
