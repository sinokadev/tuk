#!/bin/sh
set -e

INSTALL_DIR="${HOME}/.local/bin"

if [ "$(uname -s)" = "Darwin" ]; then
    CONFIG_DIR="${HOME}/Library/Application Support/tuk"
else
    CONFIG_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/tuk"
fi

mkdir -p "$INSTALL_DIR" "$CONFIG_DIR"

if [ ! -f "./tuk" ] && [ -f "./tuk.c" ]; then
    cc -O2 tuk.c -o ./tuk
fi

if [ ! -f "./tuk" ]; then
    echo "Error: tuk binary not found" >&2
    exit 1
fi

cp ./tuk "$INSTALL_DIR/tuk"
chmod 755 "$INSTALL_DIR/tuk"
echo "Installed binary to $INSTALL_DIR/tuk"

if [ ! -f "$CONFIG_DIR/tuk.toml" ]; then
    cat > "$CONFIG_DIR/tuk.toml" <<'EOF'
include = ["./tuk.toml"]

[tasks]
init = "tuk-build init {args}"
add = "tuk-build add {args}"
remove = "tuk-build remove {args}"
build = "tuk-build build {args}"
run = "tuk-build run {args}"
EOF
    echo "Created default config at $CONFIG_DIR/tuk.toml"
else
    echo "Config already exists at $CONFIG_DIR/tuk.toml (skipped)"
fi

case ":$PATH:" in
    *":$INSTALL_DIR:"*) ;;
    *)
        echo "Add this to your shell profile (~/.bashrc or ~/.zshrc):"
        echo "  export PATH=\"$INSTALL_DIR:\$PATH\""
        ;;
esac
