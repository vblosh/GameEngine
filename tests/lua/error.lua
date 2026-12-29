local function deeplyNested()
    error('intentional Lua failure')
end

function OnStart()
    deeplyNested()
end
