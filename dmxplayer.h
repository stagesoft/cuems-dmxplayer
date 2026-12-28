/* LICENSE TEXT

    dmxplayer for linux based on OLA, RtMidi and oscpack libraries to
    play DMX cues with MTC sync. It also receives OSC commands to do
    some configurations dynamically.
    Copyright (C) 2020  Stage Lab & bTactic.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

*/
// SPDX-FileContributor: Ion Reguera <ion@stagelab.coop>

//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////
// Stage Lab Cuems DMX player class header file
//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////
#ifndef DMXPLAYER_H
#define DMXPLAYER_H

//////////////////////////////////////////////////////////

#include <atomic>
#include <chrono>
#include <csignal>
#include <memory>
#include <vector>
#include <list>
#include <iostream>
#include <iomanip>
#include <mutex>
#include <rtmidi/RtMidi.h>
#include "dmxdayalign.h"

#include <ola/DmxBuffer.h>
#include <ola/client/ClientWrapper.h>
#include <ola/Logging.h>
#include <ola/Callback.h>
#include <ola/io/SelectServer.h>

#include "./mtcreceiver/mtcreceiver.h"
#include "./oscreceiver/oscreceiver.h"

#include "./cuemslogger/cuemslogger.h"
#include "cuems_errors.h"
#include "cuems_constants.h"

//using namespace std;

class DmxPlayer : public OscReceiver
{
    //////////////////////////////////////////////////////////
    // Public members
    public:
        //////////////////////////////////////////
        // Constructors and destructors
        // receiver: connected already, and it must outlive the player. main builds
        // it first, because a refused MIDI connection throws (1amfwm7qc42).
        DmxPlayer(  int port,
                    const string oscRoute,
                    const bool stopOnLostFlag,
                    const bool followMTCFlag,
                    MtcReceiver &receiver
                    );
        ~DmxPlayer( void );
        //////////////////////////////////////////

        // OLA Methods
        void run( void );
        bool IsRunning() const { return m_running.load(); }

        // Set the DMX output-pipeline latency compensation in ms.
        // Values outside [0, 500] are clamped. Thread-safe (atomic).
        void setOutputLatencyMs(long ms);

    protected:
        // MTC receiver object
        MtcReceiver &mtcReceiver;                       // The MTC receiver, owned by main

        // Playing head pointer
        static std::atomic<long int> playHead;          // Current playing head position in ms

        bool stopOnMTCLost = true;                      // Do we go on playing if we lost MTC?
        bool mtcSignalLost = false;                     // Flag to check MTC signal lost?
        bool mtcSignalStarted = false;                  // Flag to check MTC signal started?
        bool followMTC = false;                         // Do we follow MTC or paused

        // OLA components
        std::unique_ptr<ola::client::OlaClientWrapper> m_olaWrapper;
        ola::io::SelectServer *olaServer = nullptr;

        // OLA connection state
        std::atomic<bool> m_olaConnected{false};
        std::atomic<bool> m_running{true};

        // DMX output-pipeline latency compensation. Added to the MTC
        // playHead so fade computations look ahead by one pipeline's
        // worth of latency (OLA + adapter + DMX wire / ArtNet node +
        // fixture electronics). Default 35 ms — midpoint of ENTTEC
        // (~31 ms typical) and ArtNet (~44 ms typical).
        std::atomic<long int> m_outputLatencyMs{35};

        // Adaptive timer state
        ola::thread::timeout_id m_currentTimeoutId = ola::thread::INVALID_TIMEOUT;
        bool m_isIdleTimer = false;

        // Data structures for managing scene transitions

        using FrameValues = std::map<uint16_t, uint8_t>;      // channel_id -> value
        using SceneValues = std::map<uint32_t, FrameValues>;  // universe_id -> FrameValues

        struct SceneTransitionInfo
        {
          SceneValues m_sceneValues;
          long int m_mtcStart = 0;
          int m_fadeTime = 0;
        };

        struct ChannelTransition
        {
          long int mtc0 = 0;
          long int mtc1 = 0;
          uint8_t val0 = 0;
          uint8_t val1 = 0;
        };

        using ChannelTransitions = std::map<uint16_t, ChannelTransition>; // channel_id -> ChannelTransition

        struct ActiveUniverse
        {
          uint32_t  m_id;
          ola::DmxBuffer m_channelsBuffer;
          int m_state = 0;
          ChannelTransitions m_channelTransitions;
        };

        // Scene transition data
        std::list<SceneTransitionInfo> m_scenes;              // SceneTransitionInfo sorted by MTC
        std::map<uint32_t, ActiveUniverse> m_activeUniverses; // universe_id -> ActiveUniverse
        SceneTransitionInfo m_nextScene;
        // m_nextScene's start: "now", relative, or an absolute engine time in
        // this process's MTC day; one the head cannot place yet sends the scene
        // to m_pendingScenes, never into m_scenes raw (DmxDayAlign)
        DmxDayAlign::BundleStart m_nextStart;
        std::list<DmxDayAlign::Pending<SceneTransitionInfo>> m_pendingScenes;
        std::atomic<std::size_t> m_pendingCount{0};   // m_pendingScenes.size(), for hasActiveWork()
        std::mutex m_scenesMutex;     // protects m_scenes and m_pendingScenes
        std::mutex m_universesMutex; // protects m_activeUniverses
        std::mutex m_dayLogMutex;     // protects m_dayKLogged
        std::vector<long> m_dayKLogged;  // k values already logged (once per k)

    protected:
        static bool SendUniverseData(   DmxPlayer* dp);
        static void OnFetchDMX(DmxPlayer* dp, uint32_t univ_id,
            const ola::client::Result&, const ola::client::DMXMetadata&, const ola::DmxBuffer&);

        void processScenes();
        void updateActiveUniverses();
        long int convertTime(const std::string_view &time);
        void resolvePendingScenes();     // OLA thread, before processScenes()
        void logDayShift(long k, long engineMs, long headMs);

        // Adaptive timer management
        void registerTimer(bool idle, bool fromCallback = false);
        bool hasActiveWork() const;
        void switchToActiveTimer();

        // OLA connection management
        bool setupOlaConnection();
        void teardownOlaConnection();
        void onOlaConnectionClosed();
        void purgeStaleScenes();

        long int startTimeStamp;
        // Start fetching universe data before transition start time
        long int universeFetchLookAheadTime = CuemsConstants::UNIVERSE_FETCH_LOOK_AHEAD_MS;

        std::atomic<int> m_inBundle {0};

    //////////////////////////////////////////////////////////
    // Private members
    private:
        // Runtime value
        int runError = 0;

    //////////////////////////////////////////////////////////
    // Protected members
    protected:
        // OSC messages processor
        virtual void ProcessMessage(    const osc::ReceivedMessage& m,
                                    const IpEndpointName& /*remoteEndpoint*/ );

        virtual void ProcessBundle( const osc::ReceivedBundle& b,
                                    const IpEndpointName& remoteEndpoint );


};

#endif // DMXPLAYER_H
