// The geas lsp command, see lspserver.hpp for the server itself
#pragma once

namespace geas {

/**
 * Serves the language server protocol over standard input and output
 * until the client sends exit or the input ends.
 * @returns {int} - the process exit code, 0 when shutdown came before exit
 */
int runLanguageServer();

}  // namespace geas
