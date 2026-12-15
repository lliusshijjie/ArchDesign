#pragma once

#include "filter_types.hpp"

#include <cstddef>
#include <string>

FilterChain::ModuleEntry makeTerminalWriteModule(std::size_t postpone_output = 1);
FilterChain::ModuleEntry makeChunkedFilterModule(bool force_chunked = false);
FilterChain::ModuleEntry makeSubReplaceFilterModule(std::string from,
                                                    std::string to,
                                                    bool clear_content_length = true);
FilterChain::ModuleEntry makeRleCompressFilterModule();

bool splitHttpWire(const std::string& wire, std::string& header_out, std::string& body_out);
bool decodeChunkedWire(const std::string& chunked_body, std::string& decoded_out);
std::string rleCompressBytes(const std::string& input);
bool rleDecompressBytes(const std::string& compressed, std::string& plain_out);
