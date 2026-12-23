-- Replaces main.lua.d/90-enable-all.lua from WirePlumber 0.4: the same, less
-- the device monitors, and the access rules, which need a D-Bus session.
load_module("metadata")
device_defaults.enable()
stream_defaults.enable()
load_script("intended-roles.lua")
load_script("suspend-node.lua")
load_script("sm-objects.lua")
