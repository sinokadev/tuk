#!/bin/sh
set -e

INSTALL_DIR="${HOME}/.local/bin"

if [ "$(uname -s)" = "Darwin" ]; then
    CONFIG_DIR="${HOME}/Library/Application Support/tuk"
else
    CONFIG_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/tuk"
fi

mkdir -p "$INSTALL_DIR" "$CONFIG_DIR" .tuk

cc -O2 bootstrap.c -o .tuk/bootstrap
./.tuk/bootstrap
rm -f .tuk/bootstrap

cp .tuk/build/tuk "$INSTALL_DIR/tuk"
cp .tuk/build/tuk-build "$INSTALL_DIR/tuk-build"
chmod 755 "$INSTALL_DIR/tuk" "$INSTALL_DIR/tuk-build"
echo "Installed tuk and tuk-build to $INSTALL_DIR"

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
