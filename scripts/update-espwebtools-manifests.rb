# Writes one ESP Web Tools manifest to install-konnected/manifests/$MANIFEST_FNAME.
#
# Per chip family (ESP8266, ESP32, ESP32_S3), <FAMILY>_IMAGE_URI adds a build with the factory
# image. <FAMILY>_OTA_URI + <FAMILY>_OTA_MD5 also add an `ota` block, which is what ESPHome's
# http_request update entity reads (issue #156); the web installer ignores it. RELEASE_URL and
# RELEASE_SUMMARY, when set, go into every `ota` block.
require 'json'

CHIP_FAMILIES = {
  'ESP8266' => 'ESP8266',
  'ESP32' => 'ESP32',
  'ESP32-S3' => 'ESP32_S3'
}.freeze

def env(name)
  value = ENV[name]
  value.nil? || value.empty? ? nil : value
end

manifest = {
  name: ENV.fetch('MANIFEST_NAME'),
  version: ENV.fetch('MANIFEST_VERSION'),
  builds: []
}

CHIP_FAMILIES.each do |family, prefix|
  image = env("#{prefix}_IMAGE_URI") or next
  build = { chipFamily: family, parts: [{ path: image, offset: 0 }] }

  ota_uri = env("#{prefix}_OTA_URI")
  if ota_uri
    md5 = env("#{prefix}_OTA_MD5").to_s.downcase
    abort "#{prefix}_OTA_MD5 must be the 32-hex-digit MD5 of #{ota_uri}, got #{md5.inspect}" unless md5.match?(/\A\h{32}\z/)
    # The device offers an update whenever `version` != its own project_version, so a
    # combined "1.2 / 3.4" version (one manifest, several models) would offer one forever.
    abort "an ota block needs a single-model manifest; version is #{manifest[:version].inspect}" if manifest[:version].include?('/')

    build[:ota] = {
      path: ota_uri,
      md5: md5,
      release_url: env('RELEASE_URL'),
      summary: env('RELEASE_SUMMARY')
    }.compact
  end

  manifest[:builds] << build
end

abort 'no builds: set at least one <FAMILY>_IMAGE_URI' if manifest[:builds].empty?

json = JSON.dump(manifest)
puts json
File.write("install-konnected/manifests/#{ENV.fetch('MANIFEST_FNAME')}", json)
