# Tests for scripts/update-espwebtools-manifests.rb (issue #156).
#
# The script writes the manifests the web installer flashes from. GDO blaQ release firmware also
# polls one with ESPHome's http_request update entity, which reads an `ota` block per build.
# `update_view` below mirrors what http_request_update.cpp accepts, so a manifest that passes it
# is one the device can act on.
#
#   make -C test/unit/espwebtools_manifest
#   make -C test/unit/espwebtools_manifest SCRIPT=/tmp/old/scripts/update-espwebtools-manifests.rb
require 'json'
require 'open3'
require 'tmpdir'
require 'fileutils'
require 'minitest/autorun'

DEFAULT_SCRIPT = File.join(__dir__, '../../../scripts/update-espwebtools-manifests.rb')
SCRIPT = File.expand_path(ENV['SCRIPT'].to_s.empty? ? DEFAULT_SCRIPT : ENV['SCRIPT'])

BASE = 'https://konnected-io.s3.us-east-2.amazonaws.com/builds/esphome/2027.1.0'
Q_BIN = "#{BASE}/konnected-esphome-garage-door-GDOv2-Q-1.8.0.bin"
Q_OTA = "#{BASE}/konnected-esphome-garage-door-GDOv2-Q-1.8.0.ota.bin"
Q_MD5 = '0123456789abcdef0123456789abcdef'

class ManifestScriptTest < Minitest::Test
  # Runs the script the way build.yml does: from a directory holding install-konnected/manifests.
  def run_script(env)
    Dir.mktmpdir do |dir|
      FileUtils.mkdir_p(File.join(dir, 'install-konnected/manifests'))
      out, err, status = Open3.capture3(env, 'ruby', SCRIPT, chdir: dir)
      path = File.join(dir, 'install-konnected/manifests', env.fetch('MANIFEST_FNAME'))
      written = File.exist?(path) ? File.read(path) : nil
      return { out: out, err: err, ok: status.success?, written: written }
    end
  end

  # What ESPHome's http_request update entity would make of this manifest on a chip of `variant`
  # (ESPHOME_VARIANT), or the reason it would reject it. Mirrors http_request_update.cpp.
  def update_view(json, variant)
    root = JSON.parse(json)
    return :missing_fields unless root['name'].is_a?(String) && root['version'].is_a?(String) && root['builds'].is_a?(Array)

    root['builds'].each do |build|
      return :missing_fields unless build['chipFamily'].is_a?(String)
      next unless build['chipFamily'] == variant

      ota = build['ota']
      return :missing_fields unless ota.is_a?(Hash) && ota['path'].is_a?(String) && ota['md5'].is_a?(String)

      return { version: root['version'], title: root['name'], firmware_url: ota['path'], md5: ota['md5'],
               release_url: ota['release_url'], summary: ota['summary'] }
    end
    :no_build_for_variant
  end

  def gdov2_q_env(extra = {})
    {
      'MANIFEST_NAME' => 'Konnected GDO blaQ (GDOv2-Q)',
      'MANIFEST_FNAME' => 'esphome-gdov2-q.json',
      'MANIFEST_VERSION' => '1.8.0',
      'ESP32_S3_IMAGE_URI' => Q_BIN
    }.merge(extra)
  end

  def with_ota(extra = {})
    gdov2_q_env({ 'ESP32_S3_OTA_URI' => Q_OTA, 'ESP32_S3_OTA_MD5' => Q_MD5 }.merge(extra))
  end

  # --- New: the ota block the update entity needs ---------------------------------------------

  def test_gdov2_q_manifest_is_usable_by_the_update_entity
    r = run_script(with_ota('RELEASE_URL' => 'https://github.com/konnected-io/konnected-esphome/releases/tag/2027.1.0',
                            'RELEASE_SUMMARY' => '2027.1.0'))
    assert r[:ok], r[:err]
    view = update_view(r[:written], 'ESP32-S3')
    assert_equal({ version: '1.8.0', title: 'Konnected GDO blaQ (GDOv2-Q)', firmware_url: Q_OTA, md5: Q_MD5,
                   release_url: 'https://github.com/konnected-io/konnected-esphome/releases/tag/2027.1.0',
                   summary: '2027.1.0' }, view)
  end

  def test_ota_block_sits_beside_the_installer_parts
    build = JSON.parse(run_script(with_ota)[:written])['builds'].first
    assert_equal [{ 'path' => Q_BIN, 'offset' => 0 }], build['parts']
    assert_equal Q_OTA, build['ota']['path']
  end

  def test_unset_or_empty_release_fields_are_left_out
    ota = JSON.parse(run_script(with_ota('RELEASE_SUMMARY' => ''))[:written])['builds'].first['ota']
    assert_equal %w[path md5], ota.keys
  end

  def test_md5_is_lowercased
    ota = JSON.parse(run_script(with_ota('ESP32_S3_OTA_MD5' => Q_MD5.upcase))[:written])['builds'].first['ota']
    assert_equal Q_MD5, ota['md5']
  end

  def test_bad_md5_fails_and_writes_nothing
    ['', 'not-an-md5', "#{Q_MD5}0"].each do |md5|
      r = run_script(with_ota('ESP32_S3_OTA_MD5' => md5))
      refute r[:ok], "md5 #{md5.inspect} should fail"
      assert_nil r[:written]
    end
  end

  # One manifest for two models carries a "a / b" version the device would never match.
  def test_ota_block_refused_on_a_combined_version
    r = run_script(with_ota('MANIFEST_VERSION' => '1.4.0 / 1.5.0'))
    refute r[:ok]
    assert_nil r[:written]
    assert_match(/single-model/, r[:err])
  end

  # --- Kept: manifests without OTA env come out exactly as before -----------------------------

  def test_manifest_without_ota_env_is_unchanged
    r = run_script(gdov2_q_env)
    assert r[:ok], r[:err]
    assert_equal %({"name":"Konnected GDO blaQ (GDOv2-Q)","version":"1.8.0","builds":[{"chipFamily":"ESP32-S3","parts":[{"path":"#{Q_BIN}","offset":0}]}]}),
                 r[:written]
    assert_equal :missing_fields, update_view(r[:written], 'ESP32-S3')
  end

  def test_multi_chip_manifest_keeps_family_order
    r = run_script(
      'MANIFEST_NAME' => 'Konnected GDO White (GDOv1-S / GDOv2-S) for ESPHome',
      'MANIFEST_FNAME' => 'esphome-garage-door-wifi.json',
      'MANIFEST_VERSION' => '1.4.0 / 1.5.0',
      'ESP32_S3_IMAGE_URI' => 'https://x/s3.bin',
      'ESP32_IMAGE_URI' => 'https://x/esp32.bin',
      'ESP8266_IMAGE_URI' => 'https://x/esp8266.bin'
    )
    assert r[:ok], r[:err]
    assert_equal %w[ESP8266 ESP32 ESP32-S3], JSON.parse(r[:written])['builds'].map { |b| b['chipFamily'] }
    assert_equal "#{r[:written]}\n", r[:out]
  end
end
