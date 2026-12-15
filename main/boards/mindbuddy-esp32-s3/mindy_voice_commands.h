#ifndef MINDY_VOICE_COMMANDS_H
#define MINDY_VOICE_COMMANDS_H

// Plain C++ (no ESP-IDF headers) so the matcher can be unit-tested on a host.

#include <cstring>
#include <string>
#include <vector>

namespace mindy {

// True when a recognised utterance is a clear request to stop the breathing
// exercise ("Stop", "Stop breathing", "Cancel exercise", "Exit breathing",
// "Tama na", "Hunong"). The whole utterance must be the command, apart from
// polite filler words ("please", "okay", "Mindy", "po", ...), so ordinary
// sentences that merely contain "stop" ("I can't stop thinking about it",
// "don't stop") never match. Only call this while the exercise is running.
inline bool IsBreathingStopCommand(const std::string& utterance) {
    // Normalise: ASCII lower case, punctuation -> spaces, split into words.
    // Bytes >= 0x80 (UTF-8 text) stay part of a word, so they never match.
    std::vector<std::string> words;
    std::string word;
    for (char raw : utterance) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) {
            word += static_cast<char>(c);
        } else if (c >= 'A' && c <= 'Z') {
            word += static_cast<char>(c - 'A' + 'a');
        } else if (c == '\'') {
            // keep "don't" as one word
            if (!word.empty()) {
                word += '\'';
            }
        } else if (!word.empty()) {
            words.push_back(word);
            word.clear();
        }
    }
    if (!word.empty()) {
        words.push_back(word);
    }

    static const char* const kFillers[] = {"please", "ok", "okay", "hey", "mindy",
                                           "now",    "po", "the",  "it",  "just"};
    std::string command;
    for (const auto& w : words) {
        bool filler = false;
        for (const char* f : kFillers) {
            filler = filler || w == f;
        }
        if (filler) {
            continue;
        }
        if (!command.empty()) {
            command += ' ';
        }
        command += w;
    }

    static const char* const kCommands[] = {
        "stop",
        "stop stop",
        "stop breathing",
        "stop exercise",
        "stop breathing exercise",
        "cancel exercise",
        "cancel breathing",
        "cancel breathing exercise",
        "exit breathing",
        "exit exercise",
        "exit breathing exercise",
        "tama na",
        "hunong",
        "hunong na",
    };
    for (const char* c : kCommands) {
        if (command == c) {
            return true;
        }
    }
    return false;
}

}  // namespace mindy

#endif  // MINDY_VOICE_COMMANDS_H
