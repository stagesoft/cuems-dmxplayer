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
// Stage Lab Cuems DMX player main source code file
//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////

#include "main.h"
#include "cuems_constants.h"
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstdlib>
#include <rtmidi/RtMidi.h>
#include <memory>

using namespace std;
namespace fs = std::filesystem;


//////////////////////////////////////////////////////////
// Initializing static class members and global vars
DmxPlayer* myDmxPlayer;
// The timecode receiver the player follows. Built before it, closed after it and
// before the logger (its MIDI thread logs).
std::unique_ptr<MtcReceiver> mtcReceiver;
CuemsLogger* logger = NULL;

//////////////////////////////////////////////////////////
// Main application function
int main( int argc, char *argv[] ) {

    // SIGTERM catcher
    signal(SIGTERM, sigTermHandler);
    signal(SIGUSR1, sigUsr1Handler);
    signal(SIGINT, sigIntHandler);

    // We instantiate here our singleton logger object to be accessed
    // via the CuemsLogger::getLogger() function across the app
    logger = new CuemsLogger( "cuems-dmxplayer" );

    //////////////////////////////////////////////////////////
    // Parse command line
    // If there are no parameters at all...
    if ( argc < 2 ) {
        showcopyright();
        showusage();

        logger->getLogger()->logError( "Exiting with result code: " + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS) );

        exit( CUEMS_EXIT_WRONG_PARAMETERS );
    }

    // If there is at least one we parse the command line
    CommandLineParser* argParser = new CommandLineParser(argc, argv);

    // --show or -s command parse
    if ( argParser->optionExists("--show") ) {
        std::string arg = argParser->getParam("--show");

        showcopyright();

        if ( arg.empty() ) {
            showusage();
        } else if ( arg == "w" ) {
            showwarrantydisclaimer();
        } else if ( arg == "c" ) {
            showcopydisclaimer();
        }

        logger->getLogger()->logError( "Exiting with result code: " + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS) );

        exit( CUEMS_EXIT_WRONG_PARAMETERS );
    }

    // --port or -p command parse and port number retreival and check
    unsigned int portNumber = 0;

    if ( argParser->optionExists("--port") || argParser->optionExists("-p") ) {
        std::string portParam = argParser->getParam("--port");

        if ( portParam.empty() ) portParam = argParser->getParam("-p");

        if ( portParam.empty() ) {
            // Not valid port number specified after port option
            std::cout << "Not valid port number after --port or -p option." << endl;

            logger->getLogger()->logError( "Exiting with result code: " + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS) );

            exit( CUEMS_EXIT_WRONG_PARAMETERS );
        }
        else {
            try {
                portNumber = std::stoi( portParam );
                if (portNumber < CuemsConstants::MIN_PORT_NUMBER || portNumber > CuemsConstants::MAX_PORT_NUMBER) {
                    logger->getLogger()->logError( "Port number out of valid range: " + std::to_string(portNumber) );
                    exit( CUEMS_EXIT_WRONG_PARAMETERS );
                }
            } catch (const std::invalid_argument& e) {
                logger->getLogger()->logError( "Invalid port number: " + portParam );
                exit( CUEMS_EXIT_WRONG_PARAMETERS );
            } catch (const std::out_of_range& e) {
                logger->getLogger()->logError( "Port number out of range: " + portParam );
                exit( CUEMS_EXIT_WRONG_PARAMETERS );
            }
        }
    }

    // --uuid or -u command parse and offset retreival and check
    string processUuid = "";

    if ( argParser->optionExists("--uuid") || argParser->optionExists("-u") ) {
        std::string uuidParam = argParser->getParam("--uuid");

        if ( uuidParam.empty() ) uuidParam = argParser->getParam("-u");

        if ( uuidParam.empty() ) {
            logger->getLogger()->logError( "Exiting with result code: " + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS) );
            exit( CUEMS_EXIT_WRONG_PARAMETERS );
        }
        else {
            processUuid = uuidParam ;
        }
    }

    // --ciml or -c command parse and flag set
    bool stopOnLostFlag = true;

    if ( argParser->optionExists("--ciml") || argParser->optionExists("-c") ) {
            stopOnLostFlag = false ;
    }

    // --mtcfollow or -m command parse and flag set
    bool followMTCFlag = false;

    if ( argParser->optionExists("--mtcfollow") || argParser->optionExists("-m") ) {
            followMTCFlag = true;
    }

    // --output-latency-ms <int> : explicit override of the DMX output
    // pipeline latency compensation. Fed by the engine from
    // settings.xml. Sentinel -1 means "no override, use the 35 ms
    // Phase-5A default".
    long outputLatencyMs = -1;
    if ( argParser->optionExists("--output-latency-ms") ) {
        std::string latencyParam = argParser->getParam("--output-latency-ms");
        if ( !latencyParam.empty() ) {
            try {
                outputLatencyMs = std::stol(latencyParam);
            } catch ( const std::exception& e ) {
                std::cout << "Invalid integer after --output-latency-ms: "
                          << latencyParam << endl;
                logger->getLogger()->logError(
                    "Exiting with result code: "
                    + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS));
                exit(CUEMS_EXIT_WRONG_PARAMETERS);
            }
        }
    }

    delete argParser;

    // End of command line parsing
    //////////////////////////////////////////////////////////

    // Now that we now a more detailed information on the specific player
    // we change the logger slug to reflect this identification on the logs
    // If we got a uiid from command line options use only that
    if (!processUuid.empty()){
        logger->setNewSlug("d" + processUuid);
    } else {
        logger->setNewSlug("d" + std::to_string(portNumber));
        // and set processUuid to port number for midi visibility
        processUuid = std::to_string(portNumber);
    }

    if ( portNumber == 0 ) {
        std::cout << "Wrong parameters! Check usage..." << endl << endl;
        showcopyright();
        showusage();

        logger->getLogger()->logError( "Exiting with result code: " + std::to_string(CUEMS_EXIT_WRONG_PARAMETERS) );

        exit( CUEMS_EXIT_FAILED_OLA_SETUP );
    }
    else {
        // Cold-boot resilience: the engine spawns us as soon as the node boots,
        // but olad's RPC may not be accepting connections yet. Constructing
        // DmxPlayer in that window makes its OLA probe throw, and the unwinding
        // could wedge the player with no DMX output. Wait here for olad to
        // become reachable BEFORE constructing — so DmxPlayer is built exactly
        // once, after OLA is ready (no repeated construction, no leaked member
        // threads). Bounded by a generous deadline because the engine does NOT
        // respawn a dead player; on timeout we exit fatally so it is visible.
        {
            int olaWaitS = 180;
            if ( const char* env = std::getenv("CUEMS_DMX_OLA_WAIT_S") ) {
                try { olaWaitS = std::max( 0, std::stoi(env) ); }
                catch ( const std::exception& ) { /* keep default */ }
            }
            ola::InitLogging( ola::OLA_LOG_WARN, ola::OLA_LOG_STDERR );
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( olaWaitS );
            int attempt = 0;
            bool olaReady = false;
            while ( !olaReady ) {
                try {
                    // auto_start=false: only succeed against an already-running
                    // olad. With the default (true), this probe would itself
                    // fork a rogue `olad --daemon` as the cuems user (no plugdev,
                    // read-only /etc/ola) which squats :9010 and cannot drive USB
                    // DMX widgets — defeating the purpose of waiting for the real
                    // (systemd) olad. Wait for the real one instead.
                    ola::client::OlaClientWrapper probe(false);
                    olaReady = probe.Setup();
                }
                catch ( const std::exception& ) { olaReady = false; }
                if ( olaReady ) break;
                if ( std::chrono::steady_clock::now() >= deadline ) {
                    logger->logError( "olad (OLA RPC) not reachable after "
                        + std::to_string(olaWaitS) + "s — exiting" );
                    delete logger;
                    exit( CUEMS_EXIT_FAILED_OLA_SETUP );
                }
                ++attempt;
                int delayMs = std::min( 500 * std::min(attempt, 10), 5000 );
                logger->logInfo( "Waiting for olad to become reachable (attempt "
                    + std::to_string(attempt) + ")" );
                std::this_thread::sleep_for( std::chrono::milliseconds(delayMs) );
            }
        }

        // MIDI gate, after the OLA one. The timecode receiver is built HERE, before
        // the player, and tried again until it is connected (1amfwm7qc42):
        //
        //  - ALSA can refuse its connection to Midi Through. At a cold boot the port
        //    may not be there, or not be connectable yet; at any time
        //    cuems-midi-connector may have wired the new port first, and the
        //    receiver's own openPort then finds it busy and throws.
        //  - Built inside DmxPlayer, after the OscReceiver base, that throw had to
        //    take the OSC listener down in its first instants, where its stop order
        //    can get lost (oscpack: Run() clears it): the process died, or hung for
        //    ever with its OSC port open. Here there is no listener yet.
        //  - The probe only LOOKS at the port list (sequencer up, and port 0, the
        //    one MtcReceiver opens, is the kernel's "Midi Through"; starts-with, so
        //    rtpmidid's mirror ports do not count). It must never connect: when a
        //    connection goes, the connector wires at once whoever has that client
        //    number, and ALSA gives a closed probe's number to the receiver. It
        //    stays open until the receiver is connected, so the number is never
        //    handed on.
        //
        // Bounded, because the engine does not start a dead player again: a loud
        // end beats a player with no timecode.
        {
            int midiWaitS = 180;
            if ( const char* env = std::getenv("CUEMS_DMX_MIDI_WAIT_S") ) {
                try { midiWaitS = std::max( 0, std::stoi(env) ); }
                catch ( const std::exception& ) { /* keep default */ }
            }
            // After a refusal, longer than the connector keeps a client number in
            // mind: 1 s of grace, looked at every 1.024 s at the latest.
            constexpr int REFUSED_PAUSE_MS = 2500;
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( midiWaitS );
            int attempt = 0;
            int refusals = 0;
            // One probe for all the rounds (getPortCount/getPortName ask the
            // sequencer each time). The RtMidiIn ctor itself throws while the
            // sequencer is not up.
            std::unique_ptr<RtMidiIn> probe;
            while ( !mtcReceiver ) {
                bool portSeen = false;
                try {
                    if ( !probe )
                        probe.reset( new RtMidiIn( MTCRECV_DEFAULT_API, "cuems-dmxplayer-midiprobe" ) );
                    portSeen = probe->getPortCount() > 0
                         && probe->getPortName(0).rfind("Midi Through", 0) == 0;
                }
                catch ( const std::exception& ) {   // RtMidiError : std::exception
                    probe.reset();                   // rebuild next round
                }

                int delayMs;
                if ( portSeen ) {
                    try {
                        mtcReceiver.reset( new MtcReceiver( MTCRECV_DEFAULT_API, "DMX_Player-" + processUuid ) );
                        break;
                    }
                    catch ( const std::exception& e ) {
                        ++refusals;
                        logger->logWarning( "MIDI connection refused (" + std::to_string(refusals)
                            + "): " + e.what() + " Trying again in "
                            + std::to_string(REFUSED_PAUSE_MS) + " ms" );
                        delayMs = REFUSED_PAUSE_MS;
                    }
                }
                else {
                    ++attempt;
                    delayMs = std::min( 500 * std::min(attempt, 10), 5000 );
                    logger->logInfo( "Waiting for 'Midi Through' MIDI input port (attempt "
                        + std::to_string(attempt) + ")" );
                }

                if ( std::chrono::steady_clock::now() >= deadline ) {
                    logger->logError( "No connection to the 'Midi Through' MIDI input port after "
                        + std::to_string(midiWaitS) + "s (" + std::to_string(refusals)
                        + " refused) — exiting" );
                    probe.reset();
                    delete logger;
                    exit( CUEMS_EXIT_NO_MIDI_PORTS_FOUND );
                }
                std::this_thread::sleep_for( std::chrono::milliseconds(delayMs) );
            }
        }

        // olad is reachable and the timecode connected — construct exactly once.
        try {
            myDmxPlayer = new DmxPlayer( portNumber, "", stopOnLostFlag, followMTCFlag, *mtcReceiver );
            if (outputLatencyMs >= 0) {
                myDmxPlayer->setOutputLatencyMs(outputLatencyMs);
            }
        }
        catch ( const std::exception& e ) {
            logger->logError( "Failed to create DmxPlayer: " + std::string(e.what()) );
            mtcReceiver.reset();
            delete logger;
            exit( CUEMS_EXIT_INIT_FAILED );
        }
    }

    //////////////////////////////////////////////////////////
    // We are running!! Let's check the USR1 signal handler
    // to let everyone know that we are running
    sigUsr1Handler( SIGUSR1 );

    try {
        myDmxPlayer->run();  // Blocks until final exit (handles reconnection internally)
    }
    catch( const std::exception &e ) {
        logger->logError(e.what());
    }

    logger->logInfo( "Exiting with result code: " + std::to_string( EXIT_SUCCESS ) );

    //////////////////////////////////////////////////////////
    // Deleting dynamic assigned elements
    delete myDmxPlayer;
    mtcReceiver.reset();
    delete logger;

}

//////////////////////////////////////////////////////////
void showcopyright( void ) {
    std::cout << "DmxPlayer - Copyright (C) 2020 Stage Lab & bTactic" << endl <<
        "This program comes with ABSOLUTELY NO WARRANTY; for details type `--show w'." << endl <<
        "This is free software, and you are welcome to redistribute it" << endl <<
        "under certain conditions; type `--show c' for details." << endl << endl;

}

//////////////////////////////////////////////////////////
void showusage( void ) {
    std::cout << "Usage :    cuems-dmxplayer --port <osc_port> [other options]" << endl << endl <<
        "           COMPULSORY OPTIONS:" << endl <<
        "           --port , -p <port_number> : OSC port to listen to." << endl << endl <<
        "           OPTIONAL OPTIONS:" << endl <<
        "           --ciml , -c : Continue If Mtc is Lost, flag to define that the player should continue" << endl <<
        "               if the MTC sync signal is lost. If not specified (standard mode) it stops on lost." << endl << endl <<
        "           --mtcfollow , -m : Start the player following MTC directly. Default is not to follow until" << endl <<
        "               it is indicated to the player through OSC." << endl << endl <<
        "           --uuid , -u <uuid_string> : indicates a unique identifier for the dmxplayer to be" << endl <<
        "               recognized in different internal identification porpouses such as OLA environment." << endl << endl <<
        "           OTHER OPTIONS:" << endl <<
        "           --show : shows license disclaimers." << endl <<
        "               w : shows warranty disclaimer." << endl <<
        "               c : shows copyright disclaimer." << endl
        << endl;
}

//////////////////////////////////////////////////////////
void showwarrantydisclaimer( void ) {
    std::cout << "Warranty disclaimer : " << endl << endl <<
        "THERE IS NO WARRANTY FOR THE PROGRAM, TO THE EXTENT PERMITTED BY" << endl <<
        "APPLICABLE LAW.  EXCEPT WHEN OTHERWISE STATED IN WRITING THE COPYRIGHT" << endl <<
        "HOLDERS AND/OR OTHER PARTIES PROVIDE THE PROGRAM \"AS IS\" WITHOUT WARRANTY" << endl <<
        "OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING, BUT NOT LIMITED TO," << endl <<
        "THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR" << endl <<
        "PURPOSE.  THE ENTIRE RISK AS TO THE QUALITY AND PERFORMANCE OF THE PROGRAM" << endl <<
        "IS WITH YOU.  SHOULD THE PROGRAM PROVE DEFECTIVE, YOU ASSUME THE COST OF" << endl <<
        "ALL NECESSARY SERVICING, REPAIR OR CORRECTION." << endl << endl;

}

//////////////////////////////////////////////////////////
void showcopydisclaimer( void ) {
    std::cout << "Copyright disclaimer : " << endl << endl <<
        "This program is free software: you can redistribute it and/or modify" << endl <<
        "it under the terms of the GNU General Public License as published by" << endl <<
        "the Free Software Foundation, either version 3 of the License, or" << endl <<
        "(at your option) any later version." << endl << endl <<
        "This program is distributed in the hope that it will be useful," << endl <<
        "but WITHOUT ANY WARRANTY; without even the implied warranty of" << endl <<
        "MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the" << endl <<
        "GNU General Public License for more details." << endl << endl <<
        "You should have received a copy of the GNU General Public License" << endl <<
        "along with this program.  If not, see <https://www.gnu.org/licenses/>." << endl << endl;
}

//////////////////////////////////////////////////////////
void sigTermHandler( int signum ) {

    std::string str = "SIGTERM received! Finishing.";
    cout << endl << endl << str << endl << endl;

    logger->getLogger()->logInfo( str );

    logger->getLogger()->logInfo( "Exiting with result code: " + std::to_string(signum) );

    if ( myDmxPlayer != NULL )
        delete myDmxPlayer;

    mtcReceiver.reset();

    if ( logger != NULL )
        delete logger;

    exit(signum);

}

//////////////////////////////////////////////////////////
void sigUsr1Handler( int /* signum */  ) {
    std::string str = "RUNNING!";
    std::cout << "[" << logger->getSlug() << "] [OK] " << str << endl;
    logger->getLogger()->logOK( str );
}

//////////////////////////////////////////////////////////
void sigIntHandler( int signum ) {
    logger->getLogger()->logInfo( "SIGINT received!" );

    logger->getLogger()->logInfo( "Exiting with result code: " + std::to_string(signum) );

    std::cout << endl;

    if ( myDmxPlayer != NULL )
        delete myDmxPlayer;

    mtcReceiver.reset();

    if ( logger != NULL )
        delete logger;

    exit(signum);

}
