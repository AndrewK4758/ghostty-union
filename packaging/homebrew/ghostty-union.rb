class GhosttyUnion < Formula
  desc "Native Qt6 terminal emulator powered by libghostty-vt with telemetry bar"
  homepage "https://github.com/AndrewK4758/ghostty-union"
  url "https://github.com/AndrewK4758/ghostty-union/archive/refs/tags/v1.7.2.tar.gz"
  sha256 "REPLACE_WITH_SOURCE_TARBALL_SHA256"
  version "1.7.2"
  license "MIT"

  depends_on "cmake" => :build
  depends_on "ninja" => :build
  depends_on "qt"

  resource "ghostty" do
    url "https://github.com/ghostty-org/ghostty.git",
        revision: "58deb5fb92503433c9da25047f9e7932b0ef1a2c"
  end

  on_arm do
    resource "zig" do
      url "https://ziglang.org/download/0.17.0/zig-aarch64-macos-0.17.0.tar.xz"
      sha256 "b607e9b9234790a008116ae5bdb71c6243b84b9fb42a53a9e70fde41c06c536a"
    end
  end

  on_intel do
    resource "zig" do
      url "https://ziglang.org/download/0.17.0/zig-x86_64-macos-0.17.0.tar.xz"
      sha256 "4f9a1c5269aa17ebda5e6d3c2b89d6cbf36f7d2b22a0306e9ab98f25f95529c6"
    end
  end

  def install
    zig_dir = buildpath/"zig-toolchain"
    vt_prefix = buildpath/"libghostty-vt-prefix"
    qt_formula = Formula["qt"]
    qt_prefix = qt_formula.opt_prefix

    resource("zig").stage do
      zig_dir.install Dir["*"]
    end
    zig_bin = zig_dir/"zig"

    resource("ghostty").stage do
      system zig_bin, "build",
             "-Demit-lib-vt",
             "-Doptimize=ReleaseFast",
             "-Dcpu=baseline",
             "-Dsimd=false",
             "-Dlib-version-string=1.1.0",
             "--prefix", vt_prefix
    end

    system "cmake", "-S", ".", "-B", "build",
           "-GNinja",
           "-DCMAKE_BUILD_TYPE=Release",
           "-DCMAKE_INSTALL_PREFIX=#{prefix}",
           "-DCMAKE_PREFIX_PATH=#{qt_prefix};#{vt_prefix}",
           "-DCMAKE_BUILD_RPATH=#{vt_prefix}/lib;#{qt_prefix}/lib",
           "-DQt6_DIR=#{qt_prefix}/lib/cmake/Qt6",
           "-DGHOSTTY_UNION_PACKAGED=ON",
           "-DGHOSTTY_UNION_PACKAGE_MANAGER=homebrew",
           "-DGHOSTTY_UNION_PRIVATE_LIBDIR=lib/ghostty-union"
    system "cmake", "--build", "build", "-j#{ENV.make_jobs}"
    if build.bottle?
      system Formula["cmake"].opt_bin/"ctest", "--test-dir", "build", "--timeout", "120", "--output-on-failure"
    end
    system "cmake", "--install", "build"

    private_lib = prefix/"lib/ghostty-union"
    private_lib.mkpath
    dylibs = Dir[vt_prefix/"lib/libghostty-vt*.dylib"].sort
    odie "No libghostty-vt dylib produced under #{vt_prefix}/lib" if dylibs.empty?
    dylibs.each do |d|
      target = private_lib/File.basename(d)
      if File.symlink?(d)
        File.symlink(File.readlink(d), target)
      else
        cp d, target, preserve: true
      end
    end

    # Stage app window icon alongside the binary for Q_OS_MACOS icon resolution.
    if (buildpath/"assets/ghostty-union.svg").exist?
      bin.install "assets/ghostty-union.svg"
    end

    exe = bin/"ghostty-union"
    real_dylibs = Dir[private_lib/"libghostty-vt*.dylib"].reject { |p| File.symlink?(p) }.sort
    odie "Primary libghostty-vt dylib not found under #{private_lib}" if real_dylibs.empty?
    primary_dylib = real_dylibs.first
    dylib_name = File.basename(primary_dylib)
    rel_ref = "@executable_path/../lib/ghostty-union/#{dylib_name}"

    real_dylibs.each do |rd|
      rd_ref = "@executable_path/../lib/ghostty-union/#{File.basename(rd)}"
      old_id = Utils.popen_read("otool", "-D", rd).lines.drop(1).first&.strip
      system "install_name_tool", "-id", rd_ref, rd if old_id && !old_id.empty?
    end

    otool_exe = Utils.popen_read("otool", "-L", exe)
    otool_exe.lines.drop(1).each do |line|
      dep = line.strip.split(/\s+/).first
      next unless dep&.include?("libghostty-vt") && dep != rel_ref

      system "install_name_tool", "-change", dep, rel_ref, exe
    end

    if otool_exe.include?("@rpath/")
      load_cmds = Utils.popen_read("otool", "-l", exe)
      unless load_cmds.include?(qt_formula.opt_lib.to_s)
        system "install_name_tool", "-add_rpath", qt_formula.opt_lib.to_s, exe
      end
    end

    # Ad-hoc sign strictly after all install_name_tool edits (dylibs first, then binary).
    real_dylibs.each do |rd|
      system "codesign", "--force", "--sign", "-", rd
    end
    system "codesign", "--force", "--sign", "-", exe
  end

  test do
    ENV["QT_QPA_PLATFORM"] = "offscreen"
    assert_match version.to_s, shell_output("#{bin}/ghostty-union --version")
  end
end
