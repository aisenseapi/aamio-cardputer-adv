#pragma once

namespace adv {
struct Result;

// Canonical strings include a trailing NUL, 27 bytes for IDs and 49 for URLs.
bool proofId(const char* input, char* id);
bool proofUrl(const char* input, char* url);
void checkProof(const char* input, Result& out);

// One pending draft and the most recent submitted proof in the app's NVS
// namespace. No message body is stored. Call saveDraft only on explicit opt-in.
bool saveDraft(const char* message, Result& out);
bool hasDraft(const char* message = nullptr);
bool draftUncertain();
bool discardDraft(); // Never deletes a draft after a possible submission.
bool lastProof(char* id);
bool lastProofMatches(const char* message);

// Each submission requires a new user confirmation. Only a matching message
// can be submitted. Checks never publish, even after a network interruption.
void anchorProof(const char* message, Result& out);
void checkSavedProof(Result& out);
}  // namespace adv
