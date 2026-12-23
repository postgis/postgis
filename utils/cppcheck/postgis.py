"""PostGIS static analysis rules enforced via cppcheck --addon."""

import re

import cppcheck

_STMT_MACRO_RE = re.compile(
    r'^#\s*define\s+[A-Za-z_][A-Za-z0-9_]*\([^)]*\)\s*'
    r'(?:do\s*\{|if\s*\(|for\s*\(|while\s*\(|switch\s*\(|'
    r'\{(?:[^;"\']|"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\')*;)'
)


@cppcheck.checker
def no_statement_macro(cfg, data):
    for d in cfg.directives:
        if _STMT_MACRO_RE.match(d.str):
            cppcheck.reportError(
                d,
                'error',
                'Avoid function-like statement or control-flow macros; '
                'use a static inline helper function instead.',
                'noStatementMacro',
            )


@cppcheck.checker
def no_goto(cfg, data):
    for tok in cfg.tokenlist:
        if tok.str == 'goto':
            cppcheck.reportError(
                tok,
                'error',
                'Avoid goto statements; use structured control flow or '
                'helper functions instead.',
                'noGoto',
            )
