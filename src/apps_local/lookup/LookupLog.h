#pragma once

#include "OnlineLookup.h"

namespace onlinelookup {

// Appends one JSON line to /lookup-log.jsonl, only while that file exists on the card.
void logLookup(const char* source, const Passage& passage, const char* outcome, const Answer& answer,
               const std::string& named = {});
const char* statusName(Status status);

}  // namespace onlinelookup
