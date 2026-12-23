@echo off
rem SiN VR skeleton tool: move where Blade's hand joints bend.
rem Same server as the hand pose tool -- the pose tool is at the same address without /skeleton.
rem Optional: the game folder, if not the default Steam one.
python "%~dp0hand_pose_tool.py" --skeleton %*
if errorlevel 1 pause
