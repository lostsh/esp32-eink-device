{ pkgs ? import <nixpkgs> { } }:

pkgs.mkShellNoCC {
  packages = [ pkgs.esptool ];
}
