#pragma once

#include "semantic_types.hpp"

#include <string>

namespace sovereign::semantic
{

// Hashing-trick fallback (always available offline).
Embedding EmbedTextHash(const std::string& text);

// Use only an Owner-selected local Ollama model; otherwise deterministic hash-v1.
// Env: OLLAMA_HOST, SOVEREIGN_EMBED_MODEL (unset => deterministic hash-v1)
Embedding EmbedText(const std::string& text, std::string* model_used = nullptr);

float CosineSimilarity(const Embedding& a, const Embedding& b);

} // namespace sovereign::semantic
